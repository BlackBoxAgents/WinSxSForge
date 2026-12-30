// forge_cli <path> -Destination <WinSxS folder>     the arguments of Update-RepairSource.ps1
// forge_cli search <family> <yyyy-MM> [-All]      -All: also all months before it, and whether there is a newer Windows
// forge_cli download <KB> <folder>
// forge_cli keep <folder> 10248,9974 [-Yes]
// forge_cli startover <folder> <image> [patches...] [-Yes]
// forge_cli deleteold <folder> [-Yes]             what startover replaced
// forge_cli status <folder>                       finishes what was interrupted, and shows the builds
// forge_cli wim <folder> [-Update]                makes WinSxS.wim of it. -Update: takes what has not changed from the one that is there
// forge_cli look <image or update> [family]        what the program sees in it. Only reads
// forge_cli build <image> <index> <work> <out.wim> [updates...]   the whole way: a temporary folder in work, then the WIM
// forge_cli check-log <wim> <CBS.log or DISM.log> check whether the components named in a repair log are in the WIM
// -AllowUnsigned, anywhere: takes updates that Microsoft did not sign. Only for tests, whose updates are fakes. The window program has nothing like it
// FORGE_STOP_AT=<fault point>[:<n>]               for tests: the program kills itself there, the n-th time
#include "cleanup.h"
#include "details.h"
#include "diagnose.h"
#include "download.h"
#include "images.h"
#include "loader.h"
#include "signature.h"
#include "startover.h"
#include "tempstore.h"
#include "wimbuild.h"
#include "../gui/version.h"
#include <windows.h>
#include <io.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace forge;
namespace fs = std::filesystem;

static int search(int argc, wchar_t** argv) {
    const bool all = argc == 5 && std::wstring(argv[4]) == L"-All";     // -All: also all months before it
    if (argc != 4 && !all) return fprintf(stderr, "usage: forge_cli search <family> <yyyy-MM> [-All]\n"), 2;
    Progress progress;
    progress.log = [](const std::wstring& s) { fprintf(stderr, "%s\n", utf8(s).c_str()); };
    for (auto& e : (all ? findAll((uint32_t)_wtoi(argv[2]), utf8(argv[3]), progress) : findMonth((uint32_t)_wtoi(argv[2]), utf8(argv[3]), progress)))
        printf("%s  %s  %u  %llu  %s%s  %s\n", utf8(e.kb).c_str(), e.date.c_str(), e.ubr, (unsigned long long)e.size,
               e.preview ? "preview " : "", e.dotnet ? ".NET" : "OS", utf8(e.title).c_str());
    if (all) for (auto& w : findNewWindows(utf8(argv[3]), progress)) printf("Not known to this program: %s\n", utf8(w).c_str());
    return 0;
}

static Progress* running;
static void cancelOnCtrlC(Progress& progress) {
    running = &progress;
    SetConsoleCtrlHandler([](DWORD) -> BOOL { running->cancel = true; return TRUE; }, TRUE);
}

static int downloadKb(int argc, wchar_t** argv) {
    if (argc != 4) return fprintf(stderr, "usage: forge_cli download <KB> <folder>\n"), 2;
    Progress progress;
    cancelOnCtrlC(progress);
    progress.log = [](const std::wstring& s) { fprintf(stderr, "%s\n", utf8(s).c_str()); };
    int last = -1;
    progress.step = [&](const std::wstring&, uint64_t done, uint64_t total) {
        int pct = total ? (int)(done * 100 / total) : 0;
        if (pct != last) fprintf(stderr, "%d%%  %llu / %llu\n", last = pct, (unsigned long long)done, (unsigned long long)total);
    };
    for (auto& e : findKb(argv[2], progress))
        for (auto& f : filesOf(e, progress)) {
            std::wstring name = f.name, kb = e.kb;
            for (auto* w : {&name, &kb}) for (auto& c : *w) c = (wchar_t)towlower(c);
            if (name.find(L"x64") == name.npos || name.find(kb) == name.npos) continue;
            std::wstring path = download(f, argv[3], progress);
            printf("%s  %s  %s OK\n", utf8(path).c_str(), f.sha256.empty() ? f.sha1.c_str() : f.sha256.c_str(), f.sha256.empty() ? "SHA-1" : "SHA-256");
            return 0;
        }
    throw Error("No x64 file for " + utf8(argv[2]) + " was found in the catalog.");
}

// What the script takes from a folder: its updates and images, and the image of an unpacked ISO (script lines 605-611)
static std::vector<std::wstring> filesIn(const fs::path& path) {
    if (!fs::is_directory(path)) {
        if (!fs::exists(path)) throw Error("Cannot find " + utf8(path.wstring()));
        return {path.wstring()};
    }
    auto isOneOf = [](const std::wstring& name, std::initializer_list<const wchar_t*> names) {
        return std::ranges::any_of(names, [&](const wchar_t* n) { return NoCaseEqual()(name, n); });
    };
    std::vector<std::wstring> files;
    for (auto& e : fs::directory_iterator(path))
        if (e.is_regular_file() && isOneOf(e.path().extension().wstring(), {L".wim", L".esd", L".iso", L".msu", L".cab"})) files.push_back(e.path().wstring());
    std::error_code none;                                 // most folders have no sources folder
    for (auto& e : fs::directory_iterator(path / L"sources", none))
        if (e.is_regular_file() && isOneOf(e.path().filename().wstring(), {L"install.wim", L"install.esd"})) files.push_back(e.path().wstring());
    if (files.empty()) throw Error("No .msu, .cab, .wim, .esd or .iso in " + utf8(path.wstring()));
    return files;
}

// Messages on lines of their own, and a percentage if a person is watching
struct Console {
    Progress progress;
    bool stepShown = false;
    int last = -1;
    Console() {
        cancelOnCtrlC(progress);
        progress.log = [this](const std::wstring& s) { say(s); };
        progress.warn = [this](const std::wstring& s) { say(L"WARNING: " + s); };
        if (_isatty(_fileno(stdout))) progress.step = [this](const std::wstring& what, uint64_t done, uint64_t total) {
            int pct = total ? (int)(done * 100 / total) : 0;
            if (pct != last || !stepShown) printf("\r%3d%%  %-30s", last = pct, utf8(what).c_str());
            stepShown = true;
        };
    }
    void say(const std::wstring& s) {
        printf("%s%s\n", stepShown ? "\n" : "", utf8(s).c_str());
        fflush(stdout);                                   // "waiting for another run" must show up in a log file too
        stepShown = false;
    }
};

static bool isYes(const wchar_t* argument) { return NoCaseEqual()(argument, L"-Yes"); }

// One that is there, if only because something was interrupted: a mistyped folder must not become a new repair source
static RepairSource openExisting(const wchar_t* folder, Progress& progress) {
    auto root = rootFromChoice(fs::absolute(folder).wstring());
    if (std::ranges::none_of(std::initializer_list<const wchar_t*>{L"WinSxS", L"_new", L"_removed", L"WinSxS_old"}, [&](auto name) { return present(joinPath(root, name)); }))
        throw Error("There is no repair source in " + utf8(root));
    return RepairSource(root, progress);
}

static int status(int argc, wchar_t** argv) {
    if (argc != 3) return fprintf(stderr, "usage: forge_cli status <folder>\n"), 2;
    Console console;
    auto source = openExisting(argv[2], console.progress);
    for (auto& r : source.history().rows()) console.say(r.build + L"  " + r.edition + L"  " + r.loaded + L"  " + r.gb + L" GB  " + r.source);
    return source.problem.empty() ? 0 : 1;
}

// Without -Yes it only says what it would do
static int startOver(int argc, wchar_t** argv) {
    bool yes = argc > 4 && isYes(argv[argc - 1]);
    if (yes) argc--;
    if (argc < 4) return fprintf(stderr, "usage: forge_cli startover <folder> <image> [patches...] [-Yes]\n"), 2;
    std::vector<std::wstring> files;
    for (int i = 3; i < argc; i++) {
        files.push_back(fs::absolute(argv[i]).wstring());
        if (!fs::is_regular_file(longPath(files.back()))) throw Error("Cannot find the file " + utf8(files.back()));
    }
    Console console;
    auto source = openExisting(argv[2], console.progress);
    console.say(L"A new repair source from " + files[0] + (files.size() > 1 ? L", then these patches:" : L""));
    for (size_t i = 1; i < files.size(); i++) console.say(L"  " + files[i]);
    console.say(L"It replaces " + source.winsxs() + L", which is kept as WinSxS_old. PCs older than the image may not be repairable from the new one.");
    if (!yes) return console.say(L"Nothing was changed. Add -Yes to do it."), 0;
    auto failed = buildFresh(source, {files[0], {files.begin() + 1, files.end()}}, console.progress);
    if (!failed.empty()) console.say(L"These patches are not in the new source: " + failed);
    if (auto r = swapIn(source, console.progress); r != SwapResult::Done) {
        console.say((r == SwapResult::InUse ? L"The new source is ready, but not in place." : L"The new source is not completely in place.") + std::wstring(L" This command tries it again: forge_cli status \"") + source.root() + L"\"");
        return 1;
    }
    console.say(failed.empty() ? L"Done" : L"Done, but not with all patches");
    return failed.empty() ? 0 : 1;
}

static int deleteOldSource(int argc, wchar_t** argv) {
    bool yes = argc == 4 && isYes(argv[3]);
    if (argc != 3 && !yes) return fprintf(stderr, "usage: forge_cli deleteold <folder> [-Yes]\n"), 2;
    Console console;
    auto source = openExisting(argv[2], console.progress);
    if (!yes) return console.say(L"This deletes WinSxS_old, builds_old.csv and builds_old in " + source.root() + L". Nothing was changed. Add -Yes to do it."), 0;
    deleteOld(source, console.progress);
    console.say(L"Done");
    return 0;
}

static int wim(int argc, wchar_t** argv) {
    bool update = argc == 4 && !_wcsicmp(argv[3], L"-Update");
    if (argc != 3 && !update) return fprintf(stderr, "usage: forge_cli wim <folder> [-Update]\n"), 2;
    Console console;
    auto source = openExisting(argv[2], console.progress);
    buildRepairWim(source, console.progress, update ? WimWay::Update : WimWay::Full);
    if (!placeRepairWim(source)) {
        dropNewWim(source.root());
        throw Error("The old WinSxS.wim is in use, so it stays, and the new one was thrown away. Try again later.");
    }
    console.say(L"Done");
    return 0;
}

static int look(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) return fprintf(stderr, "usage: forge_cli look <image or update> [family]\n"), 2;
    Console console;
    auto& progress = console.progress;
    progress.debug = progress.log;
    auto file = fs::absolute(argv[2]).wstring();
    if (!isImageName(file)) {
        auto u = peekUpdate(file, argc == 4 ? wcstoul(argv[3], nullptr, 10) : 26100, progress);
        console.say(u.kb + L"  " + u.title + L"  " + u.date + L"  " + u.package + L" " + u.version + L"  " + std::to_wstring(u.size) + L" bytes  ubr " + std::to_wstring(u.ubr) + (u.dotnet ? L"  .NET" : L"") + (u.needed ? L"" : L"  not needed"));
        return 0;
    }
    auto f = readImageFile(file, progress);
    console.say(f.inside + (f.iso ? L" in an ISO, " : L", ") + std::to_wstring(f.size) + L" bytes");
    OpenImage image(file, progress);
    const wchar_t* const states[] = {L"staged", L"superseded", L"installed", L"other"};
    for (auto& e : f.editions) {
        console.say(std::to_wstring(e.index) + L"  " + e.name + L"  " + windowsName(e.build) + L" " + versionOf(e) + L" " + shortEdition(e) + L"  " + e.arch + L" " + e.language + L"  " + std::to_wstring(e.build) + L"." + std::to_wstring(e.spBuild) + L"  " + whyNotLoadable(e));
        auto d = readDetails(image.wim(), e.index, progress);
        if (!d.readable) console.say(L"   what is installed cannot be read");
        for (auto* list : {&d.updates, &d.languages}) for (auto& u : *list) console.say(L"   " + u.name + L" " + u.version + L"  " + states[(int)u.state] + L"  " + u.kb + L"  " + u.title);
        for (auto& x : d.features) console.say(L"   feature " + x.name + L": " + x.state);
    }
    return 0;
}

static int build(int argc, wchar_t** argv) {
    if (argc < 6) return fprintf(stderr, "usage: forge_cli build <image> <index> <work> <out.wim> [updates...]\n"), 2;
    Console console;
    auto& progress = console.progress;
    auto start = GetTickCount64();
    auto say = [&](const std::wstring& what) { console.say(L"[" + std::to_wstring((GetTickCount64() - start) / 1000) + L" s] " + what); };
    auto path = [](const wchar_t* p) { return fs::absolute(p).wstring(); };
    auto file = readImageFile(path(argv[2]), progress);
    auto edition = std::ranges::find(file.editions, _wtoi(argv[3]), &Edition::index);
    if (edition == file.editions.end()) throw Error("There is no edition " + utf8(argv[3]) + " in " + utf8(file.path));
    std::vector<std::wstring> updates;
    for (int i = 6; i < argc; i++) updates.push_back(path(argv[i]));
    StagePlan plan;
    auto source = stageEdition(path(argv[4]), file, *edition, progress, {}, &plan);
    say((plan.reuse ? L"Used again: " : L"Staged in ") + source->root());
    for (auto& u : plan.updates) say(L"It has " + u.edition + L" " + u.build + L" in it");
    say(std::to_wstring(plan.originals.updated) + L" updated components, " + std::to_wstring(plan.originals.lost) + L" without the original" + (fewOriginals(plan.originals) ? L": too many" : L""));
    if (!updates.empty()) {                               // as the window does: not whole from the first file that an update moves in to the last
        LostFiles lost;
        source->beforeMove = [&](const FileMap& have) { markMoving(*source, have, lost); };
        struct Whole { RepairSource& s; LostFiles& lost; Progress& p; ~Whole() { if (!s.unlisted) try { markStaged(s, true, lost, p); } catch (...) {} } } whole{*source, lost, progress};
        loadFiles(updates, *source, progress);
    }
    say(L"Updates are in");
    auto lines = checkStore(*source, progress);
    for (auto& line : lines) progress.warn(line);
    say(L"Folder checked");
    if (!lines.empty()) throw Error("The folder is not complete, so no WIM was made.");
    for (auto& r : source->history().rows()) if (r.skipped) say(r.edition + L" " + r.build + L": " + std::to_wstring(r.skipped) + L" left out");
    auto wim = buildWimTo(*source, path(argv[5]), progress, true, madeOf(*source, file, *edition, L"WinSxSForge " + wide(FORGE_VERSION_TEXT)));
    say(Wim(wim, progress).description(1));
    markWimMade(*source, wim);
    say(L"Done: " + wim);
    return 0;
}

// Shows what would go; only -Yes removes it
static int keep(int argc, wchar_t** argv) {
    bool yes = argc == 5 && isYes(argv[4]);
    auto ticked = argc == 4 || yes ? parseBuilds(argv[3]) : std::set<uint32_t>{};
    if (ticked.empty()) return fprintf(stderr, "usage: forge_cli keep <folder> \"10248,9974\" [-Yes]\n"), 2;
    Console console;
    auto& progress = console.progress;
    auto source = openExisting(argv[2], progress);
    if (yes && source.undone) throw Error("An earlier clean-up was undone, so this one was not started. Run the command without -Yes to see what it would remove now, or run it again.");
    auto plan = planKeep(indexSource(source, progress), source.history(), source.family(), ticked);
    for (auto& [build, count] : plan.missing)
        progress.warn(L"Build " + std::to_wstring(build) + L" is not complete in this repair source: " + std::to_wstring(count) + L" of the components it had when it was loaded are missing.");
    for (auto& f : plan.remove) console.say(f);
    console.say(std::to_wstring(plan.remove.size()) + L" components to remove, " + gbText(plan.removeBytes) + L" GB. " + gbText(plan.keepBytes) + L" GB stay.");
    if (!yes) return console.say(L"Nothing was changed. Add -Yes to remove them."), 0;
    applyKeep(source, plan, ticked, progress);
    console.say(L"Done");
    return 0;
}

static int load(int argc, wchar_t** argv) {
    std::wstring path, destination;
    for (int i = 1; i < argc; i++) {
        if (NoCaseEqual()(argv[i], L"-Destination") && i + 1 < argc) destination = argv[++i];
        else if (path.empty() && argv[i][0] != L'-') path = argv[i];
        else path.clear(), i = argc;
    }
    if (path.empty() || destination.empty()) {            // no default destination: a forgotten argument must not write to a source in use
        fprintf(stderr, "usage: forge_cli <path> -Destination <WinSxS folder> | search <family> <yyyy-MM> [-All] | download <KB> <folder> | keep <folder> <builds> [-Yes] | startover <folder> <image> [patches...] [-Yes] | deleteold <folder> [-Yes] | status <folder> | wim <folder> [-Update] | look <image or update> [family] | build <image> <index> <work> <out.wim> [updates...]\n");
        return 2;
    }
    Console console;
    auto& progress = console.progress;
    auto from = fs::absolute(path);
    RepairSource source(rootFromChoice(fs::absolute(destination).wstring()), progress);
    auto files = filesIn(from);
    console.say(std::to_wstring(files.size()) + L" file(s) in " + from.wstring() + L" -> " + source.winsxs());
    loadFiles(files, source, progress);
    return 0;
}

// Ends the program as a power cut would: no destructor runs
static void stopWhereAsked() {
    static std::wstring name;
    static int left = 1;
    wchar_t value[100];
    DWORD n = GetEnvironmentVariableW(L"FORGE_STOP_AT", value, (DWORD)std::size(value));
    if (!n || n >= std::size(value)) return;
    name = value;
    if (auto colon = name.find(L':'); colon != name.npos) {
        left = _wtoi(name.c_str() + colon + 1);
        name.resize(colon);
    }
    faultPoint = [](const wchar_t* at) { if (name == at && !--left) TerminateProcess(GetCurrentProcess(), 99); };
}

static int checkLogCmd(int argc, wchar_t** argv) {
    if (argc != 4) return fprintf(stderr, "usage: forge_cli check-log <wim> <log>\n"), 2;
    Progress progress;
    cancelOnCtrlC(progress);
    auto res = checkRepairLog(argv[2], argv[3], progress);
    printf("%s\n", utf8(formatLogCheck(res)).c_str());
    return std::ranges::any_of(res.components, [](auto& f) { return !f.inWim; }) ? 1 : 0;
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    stopWhereAsked();
    if (auto end = std::remove_if(argv + 1, argv + argc, [](wchar_t* a) { return !_wcsicmp(a, L"-AllowUnsigned"); }); end != argv + argc) {
        argc = (int)(end - argv);
        allowUnsigned = true;
        fprintf(stderr, "-AllowUnsigned: the signatures of updates are not checked.\n");
    }
    try {
        if (argc >= 2 && std::wstring(argv[1]) == L"search") return search(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"download") return downloadKb(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"keep") return keep(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"startover") return startOver(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"deleteold") return deleteOldSource(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"status") return status(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"wim") return wim(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"look") return look(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"build") return build(argc, argv);
        if (argc >= 2 && std::wstring(argv[1]) == L"check-log") return checkLogCmd(argc, argv);
        return load(argc, argv);
    }
    catch (const std::exception& e) { fprintf(stderr, "%s\n", e.what()); return 1; }
    catch (const Cancelled&) { fprintf(stderr, "Cancelled.\n"); return 1; }
}
