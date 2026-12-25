#include "tempstore.h"
#include "delta.h"
#include "loader.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <unordered_set>

namespace fs = std::filesystem;

namespace forge {

namespace {

const std::wstring kMarker = L"WinSxSForge.temp", kLock = L"_running.lock", kList = L"builds.csv", kBare = L"WinSxSForge.bare";
const std::string kFirstLine = "WinSxSForge temporary WinSxS. The program deletes this folder: keep nothing of your own in it.";
using NameSet = std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual>;
constexpr int64_t kDay = 864000000000;                    // in units of a FILETIME

struct Marker { std::wstring id, build, image, wim, store; bool staged = false; int64_t used = 0; };           // id: of the image, as in builds.csv

int64_t now() {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return (int64_t)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime);
}

std::optional<Marker> readMarker(const std::wstring& folder) {
    auto file = joinPath(folder, kMarker);
    if (isLink(folder) || !present(file) || isLink(file)) return std::nullopt;
    auto data = readFile(file);
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    if (!text.starts_with(kFirstLine + "\n")) return std::nullopt;
    auto get = [&](const char* key) {
        auto start = "\n" + std::string(key) + "=";
        auto at = text.find(start);
        if (at == text.npos) return std::wstring();
        at += start.size();
        return wide(text.substr(at, text.find('\n', at) - at));
    };
    return Marker{get("id"), get("build"), get("image"), get("wim"), get("store"), get("staged") == L"1", _wcstoi64(get("used").c_str(), nullptr, 10)};
}

void writeMarker(const std::wstring& folder, const Marker& m) {
    auto file = joinPath(folder, kMarker), temp = file + L".tmp";
    writeFlushed(temp, kFirstLine + "\nid=" + utf8(m.id) + "\nbuild=" + utf8(m.build) + "\nimage=" + utf8(m.image) + "\nwim=" + utf8(m.wim) + "\nstore=" + utf8(m.store) + "\nstaged=" + (m.staged ? "1" : "0") + "\nused=" + std::to_string(m.used) + "\n");
    if (DWORD error = moveFile(temp, file, MOVEFILE_REPLACE_EXISTING)) throw Error(errorText("Cannot write", file, error));
}

// Without . and .. and without a \ at the end, so that two of them can be compared
std::wstring plain(const std::wstring& path) {
    std::wstring full(32768, L'\0');
    DWORD n = GetFullPathNameW(path.c_str(), (DWORD)full.size(), full.data(), nullptr);
    if (!n || n >= full.size()) throw Error(errorText("Not a usable folder:", path, GetLastError()));
    full.resize(n);
    while (full.size() > 3 && full.back() == L'\\') full.pop_back();
    return full;
}

bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }
std::string inUseText(const std::wstring& path) { return utf8(path) + " is in use now. Try again when that is done."; }

// Images come with thousands of manifests of old versions whose files Microsoft took out. Which ones, is kept here: later they are not taken for damage
void writeBare(RepairSource& source) {
    auto top = namesIn(source.winsxs());
    NameSet folders(top.begin(), top.end());
    std::string names;
    for (auto& r : source.history().rows()) for (auto& c : source.history().componentsOf(r).names) if (!folders.contains(c)) names += utf8(c) + "\n";
    writeFlushed(joinPath(source.root(), kBare), withChecksum(names));
}

// Empty if it is not known
std::optional<NameSet> readBare(const std::wstring& root) {
    auto file = joinPath(root, kBare);
    if (!present(file)) return std::nullopt;
    auto data = readFile(file);
    auto text = checkedLines({reinterpret_cast<const char*>(data.data()), data.size()});
    if (!text) return std::nullopt;
    NameSet names;
    for (size_t at = 0, end; at < text->size(); at = end + 1) {
        end = text->find('\n', at);
        names.insert(wide(text->substr(at, end - at)));
    }
    return names;
}

// Where it really is, whatever links lead there. The end of the path need not exist
std::wstring resolved(const std::wstring& path) {
    const auto full = plain(path);
    for (auto at = full;;) {
        HANDLE h = CreateFileW(longPath(at).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            std::wstring real(32768, L'\0');
            const DWORD n = GetFinalPathNameByHandleW(h, real.data(), (DWORD)real.size(), VOLUME_NAME_DOS);
            CloseHandle(h);
            if (!n || n >= real.size()) return longPath(full);
            real.resize(n);
            auto rest = full.substr(at.size());
            if (rest.starts_with(L'\\')) rest.erase(0, 1);
            return rest.empty() ? real : joinPath(real, rest);
        }
        const auto cut = at.rfind(L'\\');
        if (cut == at.npos || cut < 2 || at.size() <= 3) return longPath(full);
        at.resize(cut == 2 ? 3 : cut);
    }
}

TempFolder folderFrom(const std::wstring& path, const Marker& m) {
    TempFolder t{path, path.substr(path.rfind(L'\\') + 1), m.build, m.image, 0, m.used, m.staged && present(joinPath(path, kList)), !m.wim.empty(), m.id, m.store};
    const auto list = joinPath(path, kList);
    if (!present(list)) return t;
    std::vector<uint8_t> data;                            // read once, so that a lock that ends or begins meanwhile is not taken for damage
    try { data = readFile(list); }
    catch (const Error&) { t.staged = false, t.unread = present(list); return t; }
    try {
        // shortcut: what builds.csv says was added, to 0.01 GB, as counting 100,000 files takes seconds. Count them if that is ever too rough
        for (auto& r : rowsOf(data, list)) t.bytes += (uint64_t)(_wtof(r.gb.c_str()) * 1073741824.0);
    }
    catch (const Error&) { t.staged = false; }            // damaged. It stays known as ours, so that it can be deleted
    return t;
}

// The lock that a RepairSource has as long as it is open. Gone when closed
struct Lock {
    HANDLE h;
    explicit Lock(const std::wstring& folder) : h(CreateFileW(longPath(joinPath(folder, kLock)).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr)) {
        if (h != INVALID_HANDLE_VALUE) return;
        DWORD error = GetLastError();
        throw Error(error == ERROR_SHARING_VIOLATION ? inUseText(folder) : errorText("Cannot delete", folder, error));
    }
    ~Lock() { close(); }
    void close() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
};

}

std::vector<TempFolder> tempFolders(const std::wstring& work) {
    std::vector<TempFolder> found;
    for (auto& name : namesIn(work)) try {
        auto path = joinPath(work, name);
        if (auto m = readMarker(path)) found.push_back(folderFrom(path, *m));
    }
    catch (const Error&) {}                               // being deleted or written just now: the next look shows it
    std::ranges::sort(found, std::greater{}, &TempFolder::used);
    return found;
}

int daysOld(const TempFolder& t) { return t.used <= 0 ? 0 : (int)std::max<int64_t>(0, (now() - t.used) / kDay); }      // not known: not old

std::vector<TempFolder> oldTemps(const std::wstring& work, int days, const std::wstring& but) {
    if (days <= 0) return {};
    auto found = tempFolders(work);
    auto keep = but.empty() ? but : plain(but);
    std::erase_if(found, [&](auto& t) { return daysOld(t) < days || same(plain(t.path), keep); });
    return found;
}

void dropTemp(const std::wstring& work, const std::wstring& chosen, Progress& progress) {
    auto path = plain(chosen), parent = plain(work);
    size_t cut = path.rfind(L'\\');
    if (cut == path.npos || !same(plain(path.substr(0, cut + 1)), parent) || same(path, parent) || !readMarker(path))
        throw Error(utf8(path) + " is not a temporary folder of this program, so it is not deleted.");
    Lock lock(path);
    removeTree(joinPath(path, kList));                    // first: if this is stopped, what is left is not taken for whole. Needs no space on a full disk
    std::vector<std::wstring> all;                        // what is in the folders first, so that there is one bar for all of it
    for (auto& name : namesIn(path)) {
        if (same(name, kMarker) || same(name, kLock)) continue;
        const auto part = joinPath(path, name);
        auto from = part;
        for (auto sub : {L"", L"Windows", L"WinSxS"}) {   // the many folders of _staging are down there
            if (*sub) from = joinPath(from, sub);
            std::error_code ec;
            if (isLink(from) || !fs::is_directory(longPath(from), ec)) { from.clear(); break; }
            if (!same(name, L"_staging")) break;
        }
        if (!from.empty()) for (auto& i : namesIn(from)) all.push_back(joinPath(from, i));
        all.push_back(part);
    }
    for (size_t i = 0; i < all.size(); i++) {
        progress.check();
        removeTree(all[i]);
        faultPoint(L"temp-deleting");
        if (progress.step) progress.step(L"Deleting", i + 1, all.size());
    }
    lock.close();
    removeTree(path);                                     // the marker goes last: until then it is known as ours
}

namespace {

bool isImage(const Row& r) { return r.id.find(L'/') != r.id.npos; }

// Whole, and nothing was left half done in it. The marker says so since 0.05, which also writes down the store. Before, a _staging could mean that half an update was moved
bool isWhole(const TempFolder& t) {
    if (!t.staged || (t.store.empty() && present(joinPath(t.path, L"_staging")))) return false;
    const auto rows = History(t.path).rows();
    return !rows.empty() && isImage(rows[0]);
}

// Without making the lock, as this is only a look
bool isBusy(const std::wstring& folder) {
    HANDLE h = CreateFileW(longPath(joinPath(folder, kLock)).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return false;
}

std::wstring buildText(const Edition& e) { return std::to_wstring(e.build) + L"." + std::to_wstring(e.spBuild); }
std::wstring imageId(const Wim& wim, const Edition& e) { return wim.guid() + L"/" + std::to_wstring(e.index); }

StagePlan planFor(const std::wstring& work, const Wim& wim, const ImageFile& file, const Edition& edition, Progress& progress, const StageWish& wish) {
    auto images = wim.images();
    if (std::ranges::none_of(images, [&](auto& i) { return i.index == edition.index && i.edition == edition.id && i.build == edition.build && i.spBuild == edition.spBuild; }))
        throw Error(utf8(file.path) + " has changed since it was added. Remove it from the list and add it again.");
    const auto shown = shortEdition(edition), version = versionOf(edition), at = plain(work), base = joinPath(at, updatesFolder(edition));
    const auto second = base + L"_" + (version.empty() ? std::to_wstring(edition.build) : version) + L"_" + shown;
    // They come from the file, and become the name of a folder
    for (auto& part : {shown, version}) if (!std::ranges::all_of(part, [](wchar_t c) { return c < 128 && isalnum(c); })) throw Error("This image has an edition name that is not allowed: " + utf8(part));
    if (shown.empty()) throw Error("This image has no edition name.");

    const auto info = storeOf(wim, edition.index);
    StagePlan plan;
    plan.store = info.mark, plan.bytes = info.bytes, plan.originals = info.originals;
    auto isPath = [](const std::wstring& path, const std::wstring& other) { return !other.empty() && same(path, plain(other)); };
    const auto folders = tempFolders(at);
    const auto id = imageId(wim, edition), build = buildText(edition);
    std::vector<const TempFolder*> fit;                   // up to 0.04 it was not written down which WinSxS it is. Then the image tells
    for (auto& t : folders) if (!isPath(t.path, wish.but) && (t.store.empty() ? same(t.id, id) && t.build == build : t.store == wide(info.mark))) {
        if (t.unread) throw Error(inUseText(t.path));     // else a second one of the same WinSxS would be made beside it
        if (isWhole(t)) fit.push_back(&t);
    }
    for (auto* t : fit) if (isPath(t->path, wish.fresh)) {
        plan.place = t->path, plan.goes = t->bytes;
        return plan;
    }
    if (!fit.empty()) {
        plan.place = fit[0]->path, plan.reuse = true;
        for (auto& r : History(plan.place).rows()) if (!isImage(r)) plan.updates.push_back(r);
        return plan;
    }
    for (int n = 0;; n++) {
        progress.check();
        plan.place = !n ? base : n == 1 ? second : second + L"_" + std::to_wstring(n);
        plan.goes = 0;
        if (isPath(plan.place, wish.but)) return plan;
        const auto a = GetFileAttributesW(longPath(plan.place).c_str());
        if (a == INVALID_FILE_ATTRIBUTES) return plan;
        if (!(a & FILE_ATTRIBUTE_DIRECTORY) || (a & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const auto ours = std::ranges::find_if(folders, [&](auto& t) { return same(t.path, plan.place); });
        if (ours == folders.end() ? !namesIn(plan.place).empty() : isWhole(*ours) || isBusy(plan.place)) continue;
        if (ours != folders.end() && ours->unread) throw Error(inUseText(plan.place));
        if (ours != folders.end()) {
            plan.goes = ours->bytes;
            try { for (auto& r : History(plan.place).rows()) if (!isImage(r)) plan.lost.push_back(r); }
            catch (const Error&) {}                       // damaged: nobody knows what was in it
        }
        return plan;
    }
}

void requireLoadable(const Edition& e) { if (auto why = whyNotLoadable(e); !why.empty()) throw Error(utf8(e.name) + " cannot be loaded: " + utf8(why) + "."); }

}

StagePlan planStage(const std::wstring& work, const ImageFile& file, const Edition& edition, Progress& progress, const StageWish& wish) {
    requireLoadable(edition);
    OpenImage open(file.path, progress);
    return planFor(work, open.wim(), file, edition, progress, wish);
}

std::wstring madeOf(RepairSource& source, const ImageFile& file, const Edition& edition, const std::wstring& program) {
    std::wstring updates;
    uint64_t left = 0;
    for (auto& r : source.history().rows()) {
        left += r.skipped;
        if (!isImage(r)) updates += (updates.empty() ? L"" : L", ") + (r.edition.empty() ? r.build : r.edition);
    }
    return L"Image: " + file.path.substr(file.path.rfind(L'\\') + 1) + L". Edition: " + windowsName(edition.build) + L" " + versionOf(edition) + L" " + shortEdition(edition) + L". Build: " + buildText(edition) + L". Updates: " + (updates.empty() ? L"none" : updates) + L". " +
        (left ? L"Files left out: " + std::to_wstring(left) + L". " : L"") + L"Made by " + program + L".";
}

void requireNotTemporary(const std::wstring& dir, const std::wstring& comes) {
    auto refuse = [&] { throw Error(utf8(dir) + " is in a temporary folder of this program, and would be deleted with it. Choose another folder."); };
    const auto real = resolved(dir);
    if (!comes.empty()) {
        const auto to = resolved(comes);
        if (same(real.substr(0, to.size()), to) && (real.size() == to.size() || real[to.size()] == L'\\')) refuse();
    }
    for (auto at = real;;) {
        std::optional<Marker> marker;
        try { marker = readMarker(at); }
        catch (const Error&) {}                           // such as the server itself, above its shares
        if (marker) refuse();
        const auto cut = at.rfind(L'\\');
        if (cut == at.npos || cut < 6) return;            // "\\?\C:"
        at.resize(cut);
    }
}

std::unique_ptr<RepairSource> stageEdition(const std::wstring& work, const ImageFile& file, const Edition& edition, Progress& progress, const StageWish& wish, StagePlan* done) {
    requireLoadable(edition);
    OpenImage open(file.path, progress);
    const auto plan = planFor(work, open.wim(), file, edition, progress, wish);
    if (done) *done = plan;
    const auto& path = plan.place;
    if (!wish.but.empty() && present(wish.but)) dropTemp(wish.but.substr(0, wish.but.find_last_of(L'\\') + 1), wish.but, progress);        // the work folder can be another one by now
    if (plan.reuse) {
        { Lock free(path); }                              // says so if it is in use, instead of waiting
        auto source = std::make_unique<RepairSource>(path, progress);
        source->requireReady();
        source->dropStaging();                            // left by an update that was killed before anything of it was moved
        auto m = readMarker(path);
        if (!m) throw Error("Cannot read " + utf8(joinPath(path, kMarker)));
        m->image = file.path;
        m->store = wide(plan.store);
        m->used = now();
        writeMarker(path, *m);
        if (progress.log) progress.log(path + L" already holds this WinSxS, and is used as it is.");
        return source;
    }
    if (readMarker(path)) dropTemp(work, path, progress);

    makeDirs(path);
    Marker m{imageId(open.wim(), edition), buildText(edition), file.path, L"", wide(plan.store), false, now()};
    writeMarker(path, m);
    std::unique_ptr<RepairSource> source;
    try {
        faultPoint(L"temp-marked");
        progress.check();
        source = std::make_unique<RepairSource>(path, progress);
        addEdition(open.wim(), edition.index, file.path, *source, progress);
        writeBare(*source);
        m.staged = true;
        m.used = now();
        writeMarker(path, m);
        return source;
    }
    catch (...) {
        source.reset();
        Progress quiet;                                   // progress is cancelled
        quiet.step = progress.step;
        try { dropTemp(work, path, quiet); }
        catch (const Error&) {}                           // it is not marked as staged, so the next time starts fresh
        throw;
    }
}

void markWimMade(RepairSource& source, const std::wstring& wim) {
    auto m = readMarker(source.root());
    if (!m) return;                                       // an ordinary repair source
    m->wim = wim;
    m->used = now();
    writeMarker(source.root(), *m);
}

void markStaged(RepairSource& source, bool whole) {
    auto m = readMarker(source.root());
    if (!m) return;                                       // an ordinary repair source
    m->staged = whole;
    writeMarker(source.root(), *m);
}

std::vector<std::wstring> checkStore(RepairSource& source, Progress& progress) {
    progress.check();
    std::vector<std::wstring> lines;
    NameSet listed, bare;
    auto known = readBare(source.root());
    if (known) bare = std::move(*known);
    for (auto& r : source.history().rows()) {
        auto list = source.history().componentsOf(r);
        if (!list.exact && (r.added || !list.names.empty())) lines.push_back(L"The list of what came with " + r.build + L" (" + r.edition + L") is damaged or missing.");
        listed.insert(list.names.begin(), list.names.end());
        if (!known && r.id.find(L'/') != r.id.npos) bare.insert(list.names.begin(), list.names.end());     // an image that was not staged: its folders cannot be judged
    }
    const auto manifests = joinPath(source.winsxs(), L"Manifests");
    auto top = namesIn(source.winsxs()), files = namesIn(manifests);
    NameSet folders(top.begin(), top.end()), signedBy(files.begin(), files.end());
    std::vector<std::wstring> without;                    // many components have only a manifest, which then lists no files
    for (auto& c : listed) {
        progress.check();
        if (!signedBy.contains(c + L".manifest")) lines.push_back(c + L": its manifest is missing.");
        else if (!folders.contains(c) && !bare.contains(c)) without.push_back(c);
    }
    std::vector<std::wstring> problems(without.size());
    auto base = manifestBase(wcpDll(source.winsxs(), top));
    forEachParallel(without.size(), L"Checking the folder", progress, [&](size_t i) {
        auto m = readManifest(joinPath(manifests, without[i] + L".manifest"), base);
        if (!m) problems[i] = without[i] + L": its manifest cannot be read.";
        else if (!m->files.empty()) problems[i] = without[i] + L": its folder is missing.";
    });
    for (auto& p : problems) if (!p.empty()) lines.push_back(std::move(p));
    std::ranges::sort(lines);
    return lines;
}

}
