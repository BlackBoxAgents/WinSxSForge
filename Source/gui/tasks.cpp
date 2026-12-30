#include "tasks.h"
#include "copyfile.h"
#include "download.h"
#include "iso.h"
#include "loader.h"
#include "signature.h"
#include "source.h"
#include "version.h"
#include "wimbuild.h"
#include "wimlist.h"
#include "workfolder.h"
#include <winioctl.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <span>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace forge {

namespace {

bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }
bool endsWith(const std::wstring& path, const wchar_t* extension) { return same(fs::path(path).extension().wstring(), extension); }
bool isUpdateName(const std::wstring& path) { return endsWith(path, L".msu") || endsWith(path, L".cab"); }

std::wstring oneLine(const std::exception& e) {
    auto text = wide(e.what());
    std::erase(text, L'\r');
    std::ranges::replace(text, L'\n', L' ');
    return text;
}

uint64_t sizeOf(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a) ? (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow : 0;
}

struct Found { std::wstring name; uint64_t size; int64_t written; };

std::vector<Found> filesIn(const std::wstring& dir, const std::function<bool(const std::wstring&)>& wanted) {
    std::vector<Found> files;
    if (dir.empty()) return files;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileExW(longPath(joinPath(dir, L"*")).c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return files;
    auto time = [](const FILETIME& t) { return (int64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; };
    do {
        if (!(d.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && wanted(d.cFileName))
            files.push_back({d.cFileName, (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow, time(d.ftLastWriteTime)});
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return files;
}

int64_t nowTime() {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return (int64_t)t.dwHighDateTime << 32 | t.dwLowDateTime;
}

// The updates that this program has downloaded: a line "<time of the last use>\t<path>" for each
constexpr const wchar_t* kDownloads = L"downloads.txt";
struct Own { int64_t used; std::wstring file; };
std::mutex ownLock;                                       // a build and a download can end at the same time

std::vector<Own> readOwn() {
    const auto text = loadList(kDownloads);
    std::vector<Own> list;
    for (size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        const auto line = wide(std::string_view(text).substr(at, end - at));
        at = end + 1;
        const auto tab = line.find(L'\t');
        if (const auto used = _wcstoi64(line.c_str(), nullptr, 10); used > 0 && tab != line.npos && isUpdateName(line)) list.push_back({used, line.substr(tab + 1)});
    }
    return list;
}

void writeOwn(const std::vector<Own>& list) {
    std::string text;
    for (auto& o : list) text += utf8(std::to_wstring(o.used) + L"\t" + o.file + L"\n");
    saveList(kDownloads, text);
}

// The files that were verified: a line "<size>\t<time>\t<path>\t<updates that it belongs to>\t<checksum>" for each, such as "KB5139773/2,KB5137285/1": the first is made of two files.
// Up to 0.05 it ended after the path. A size of 0: the file is damaged, and only what it belongs to is known
constexpr const wchar_t* kVerified = L"verified.txt";
struct Good { uint64_t size; int64_t written; std::wstring path; std::vector<PartOf> of; std::string hash; };

std::vector<Good> readGood() {
    const auto text = loadList(kVerified);
    std::vector<Good> list;
    for (size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        const auto line = wide(std::string_view(text).substr(at, end - at));
        at = end + 1;
        std::vector<std::wstring> part;
        for (size_t from = 0, tab; from <= line.size(); from = tab + 1) tab = std::min(line.find(L'\t', from), line.size()), part.push_back(line.substr(from, tab - from));
        if (part.size() < 3 || part[2].empty()) continue;
        part.resize(5);
        Good g{_wcstoui64(part[0].c_str(), nullptr, 10), _wcstoi64(part[1].c_str(), nullptr, 10), part[2], {}, utf8(part[4])};
        static const std::wregex update(L"(KB\\d+)/(\\d{1,3})");
        for (std::wsregex_iterator it(part[3].begin(), part[3].end(), update), none; it != none; ++it) g.of.push_back({(*it)[1], (size_t)_wtoi((*it)[2].str().c_str())});
        list.push_back(std::move(g));
    }
    return list;
}

bool sizeAndTime(const std::wstring& file, uint64_t& size, int64_t& written) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a)) return false;
    size = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    written = (int64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    return true;
}

const Good* noteOf(const std::vector<Good>& list, const std::wstring& file) {
    const auto g = std::ranges::find_if(list, [&](auto& x) { return same(x.path, file); });
    return g == list.end() ? nullptr : &*g;
}

bool isGood(const Good* g) {                              // since then nobody has written to it
    uint64_t size;
    int64_t written;
    return g && sizeAndTime(g->path, size, written) && g->size == size && g->written == written && g->written;
}

void writeGood(const std::vector<Good>& list) {
    std::string text;
    for (auto& g : list) {
        std::wstring updates;
        for (auto& o : g.of) updates += (updates.empty() ? L"" : L",") + o.kb + L"/" + std::to_wstring(o.files);
        text += utf8(std::to_wstring(g.size) + L"\t" + std::to_wstring(g.written) + L"\t" + g.path + (updates.empty() && g.hash.empty() ? L"" : L"\t" + updates + L"\t" + wide(g.hash)) + L"\n");
    }
    saveList(kVerified, text);
}

std::string hashOf(const CatalogFile& f) { return f.sha256.empty() ? f.sha1 : f.sha256; }

std::vector<Good> goodOnes() {                            // none if the list cannot be read: then the files are read
    std::lock_guard lock(ownLock);
    try { return readGood(); }
    catch (const Error&) { return {}; }
}

// What a WIM of this program says it is made of. Empty if it is another one
std::optional<WimList> listOf(const std::wstring& file) {
    Progress quiet;                                       // also after a Cancel
    Wim wim(file, quiet);
    if (wim.images().size() != 1 || wim.name(1) != kRepairImage) return {};
    auto list = listFrom(wim.description(1));
    if (!list) return {};
    list->id = wim.guid();
    uint64_t size;
    int64_t written = 0;
    sizeAndTime(file, size, written);
    const FILETIME f{(DWORD)written, (DWORD)(written >> 32)};
    SYSTEMTIME utc{}, t{};
    if (FileTimeToSystemTime(&f, &utc)) SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t);
    wchar_t text[32];
    swprintf(text, std::size(text), L"%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    list->made = text;
    return list;
}

// "KB5143899 - 2026-12 Windows 11 Security Update (Windows, 26100.10253)"
std::wstring listLine(const Row& row, const std::vector<UpdateInfo>& known) {
    const auto u = std::ranges::find_if(known, [&](auto& o) { return same(o.file, row.source) || (!o.kb.empty() && o.kb == row.edition); });
    const bool dotnet = u != known.end() ? u->dotnet : _wtoi(row.build.c_str()) < 10000;
    return (u != known.end() ? lineOf(*u) : row.edition.empty() ? fileOf(row.source) : row.edition) + L" (" + (dotnet ? L".NET" : L"Windows") + L", " + row.build + L")";
}

bool onUsb(const std::wstring& root) {
    HANDLE h = CreateFileW((L"\\\\.\\" + root.substr(0, 2)).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    STORAGE_PROPERTY_QUERY ask{StorageDeviceProperty, PropertyStandardQuery};
    alignas(STORAGE_DEVICE_DESCRIPTOR) char answer[1024]{};
    DWORD n = 0;
    const bool ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &ask, sizeof ask, answer, sizeof answer, &n, nullptr);
    CloseHandle(h);
    return ok && ((const STORAGE_DEVICE_DESCRIPTOR*)answer)->BusType == BusTypeUsb;
}

}

ImageRow readRow(ImageRow row, Progress& progress) {
    row.why.clear();
    if (GetFileAttributesW(longPath(row.path).c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_ACCESS_DENIED && GetLastError() != ERROR_SHARING_VIOLATION) {
        row.state = ReadState::Gone;
        return row;
    }
    try {
        row.file = readImageFile(row.path, progress);
        row.state = ReadState::Ready;
    }
    catch (const Cancelled&) { throw; }
    catch (const NotWindows& e) { row.state = ReadState::Foreign; row.why = oneLine(e); }
    catch (const std::exception& e) { row.state = ReadState::Failed; row.why = oneLine(e); }
    return row;
}

ImageDetails detailsOf(const ImageFile& file, const Edition& edition, Progress& progress) {
    try {
        OpenImage image(file.path, progress);
        return readDetails(image.wim(), edition.index, progress);
    }
    catch (const Cancelled&) { throw; }
    catch (const std::exception& e) { if (progress.log) progress.log(L"What is installed in the image cannot be read: " + wide(e.what())); }
    return {};
}

Staged runStage(const std::wstring& work, const ImageFile& file, const Edition& edition, Progress& progress, const StageWish& wish) {
    Staged s;
    StagePlan plan;
    s.path = stageEdition(work, file, edition, progress, wish, &plan)->root();
    s.reused = plan.reuse;
    for (auto& t : tempFolders(work)) if (same(t.path, s.path)) s.bytes = t.bytes;
    std::vector<std::wstring> files;
    for (auto& u : plan.updates) files.push_back(u.source);
    s.in = peekAll(files, familyOf(edition.build), progress).good;
    for (auto& u : plan.updates) if (std::ranges::none_of(s.in, [&](auto& i) { return same(i.info.file, u.source); })) {
        UpdateInfo gone;
        gone.kb = u.edition, gone.file = u.source;
        s.gone.push_back(std::move(gone));
    }
    for (auto& u : plan.lost) {
        UpdateInfo lost;
        lost.kb = u.edition, lost.file = u.source;
        s.lost.push_back(std::move(lost));
    }
    return s;
}

Peeked peekAll(const std::vector<std::wstring>& files, uint32_t family, Progress& progress) {
    Peeked p;
    for (auto& f : files) {
        progress.check();
        if (progress.step) progress.step(L"Looking into " + fileOf(f), &f - files.data(), files.size());
        try { p.good.push_back({peekUpdate(f, family, progress), loadOrder(f)}); }
        catch (const std::exception& e) { p.bad.push_back({f, oneLine(e)}); }
    }
    return p;
}

UpdatesUnder updatesUnder(const std::wstring& dir, Progress& progress) {
    UpdatesUnder found;
    std::vector<std::wstring> open{dir};                  // folder by folder, so that one that cannot be read does not end it. Links are not followed
    while (!open.empty()) {
        const auto now = open.back();
        open.pop_back();
        std::error_code e, none;
        for (fs::directory_iterator i(longPath(now), e), end; !e && i != end; i.increment(e)) {
            progress.check();
            const auto path = joinPath(now, i->path().filename().wstring());
            if (i->is_directory(none)) { if (!isLink(path)) open.push_back(path); }
            else if (isUpdateName(path) && i->is_regular_file(none)) found.files.push_back(path);
        }
        if (!e) continue;
        if (now == dir && found.files.empty() && open.empty()) throw Error(errorText("Cannot read", dir, e.value()));
        found.unread.push_back(now);
    }
    std::ranges::sort(found.files);
    return found;
}

// "" if it can be read now. A share that is away is the same as a file that is missing
static std::wstring whyUnreadable(const std::wstring& file) {
    try { HeldFile held(file); return L""; }
    catch (const Error& e) { return oneLine(e); }
}

BuildResult runBuild(const BuildOrder& order, Progress& progress, const Ask& ask, const std::function<void(size_t, StepState)>& at) {
    const auto begun = GetTickCount64();
    const auto steps = stepsOf(order, 0);
    BuildResult r;
    r.temp = order.temp;
    size_t now = steps.size() - 2;                        // the step that runs, or that an error is about
    bool replace = order.replace;
    auto begin = [&](size_t step) { progress.check(); at(now = step, StepState::Running); };
    std::unique_ptr<RepairSource> source;
    struct Failure { std::wstring what, why; };
    std::map<size_t, Failure> failed;                     // by step: the updates that are not in
    std::vector<std::wstring> in;                         // the files that are
    std::wstring lost, before;                            // the updates that a folder which is made anew does not have any more; its place
    auto oldWarn = progress.warn;
    auto oldStep = progress.step;
    struct Restore { Progress& p; decltype(oldWarn)& warn; decltype(oldStep)& step; ~Restore() { p.warn = warn; p.step = step; } } restore{progress, oldWarn, oldStep};
    // The folder does not count as whole from the first file that an update moves in to the last, so that half of one is never used after a power cut
    bool half = false;
    LostFiles losses;
    std::vector<std::wstring> left;                       // for the list of patches
    bool adding = false;                                  // what an update leaves out is counted below, in words for this window
    progress.warn = [&](const std::wstring& text) {
        if (!adding) r.remarks.push_back(text);
        if (oldWarn) oldWarn(text);
    };
    try {
        if (!order.temp.empty() && !present(joinPath(order.temp, L"WinSxS"))) {
            now = 0;
            r.temp.clear();
            throw Error("The temporary folder " + utf8(order.temp) + " is gone. Press Process again to stage it once more.");
        }
        // What can be known of the end, before the long work
        const auto target = folderOf(order.wim);
        StagePlan plan;
        if (order.temp.empty()) plan = planStage(order.work, order.image, order.edition, progress, {order.fresh});
        requireNotTemporary(target, plan.place);
        uint64_t store = plan.bytes, goes = plan.goes;
        for (auto& t : tempFolders(order.work)) if (same(t.path, plan.reuse ? plan.place : order.temp)) store = goes = t.bytes;
        requireTarget(order.wim, store);
        if (order.temp.empty() && same(volumeOf(target), volumeOf(order.work))) requireSpace(target, spaceToStage(store, goes));
        if (!replace && present(order.wim)) {             // it was not there when the window looked
            if (!ask({L"There is already a file of this name. Replace it?", order.wim + L"\n\nIt stays as it is until the new one is complete and checked."})) throw Cancelled{};
            replace = true;
        }
        // An update was taken off the list: a whole folder is deleted for one without it, so what has to go into that one must be there
        while (order.temp.empty() && !order.fresh.empty() && !plan.reuse && same(plan.place, order.fresh)) {
            std::wstring away;
            for (auto& u : order.updates) if (const auto why = whyUnreadable(u.file); !why.empty()) away += lineOf(u) + L": " + why + L"\n";
            if (away.empty()) break;
            const auto answer = ask({L"Some updates cannot be read. Should the temporary folder be made anew without them?", away + L"\nAn update was taken off the list, so the folder from before is deleted first, with all updates that are in it.", true, true});
            if (answer.kind == Answer::No) throw Cancelled{};
            if (answer.kind == Answer::Yes) break;
        }

        begin(0);
        if (order.temp.empty()) {
            if (!plan.reuse) try {
                before = plan.place;
                for (auto& row : History(before).rows())  // what the user took off is in order.in
                    if (isUpdateName(row.source) && std::ranges::none_of(order.in, [&](auto& f) { return same(f, row.source); }) && std::ranges::none_of(order.updates, [&](auto& u) { return same(u.file, row.source) || (!u.kb.empty() && u.kb == row.edition); }))
                        lost += (lost.empty() ? L"" : L", ") + (row.edition.empty() ? fileOf(row.source) : row.edition);
            }
            catch (const Error&) {}                       // damaged: nobody knows what was in it
            source = stageEdition(order.work, order.image, order.edition, progress, {order.fresh}, &plan);
            r.temp = source->root();
            if (!lost.empty()) r.remarks.push_back(L"The temporary folder was made anew. These updates were in it and are not any more, because they are not on the list: " + lost + L". Add their files if the WIM needs them.");
            lost.clear();
        }
        else source = std::make_unique<RepairSource>(order.temp, progress);
        source->requireReady();
        std::wstring more;
        for (auto& u : source->history().rows()) if (isUpdateName(u.source) && std::ranges::none_of(order.updates, [&](auto& o) { return same(o.file, u.source) || (!o.kb.empty() && o.kb == u.edition); })) more += (more.empty() ? L"" : L", ") + (u.edition.empty() ? fileOf(u.source) : u.edition);
        if (!more.empty()) r.remarks.push_back(L"These updates are not on the list, but were in the temporary folder already. Each WIM that is made from it has them too: " + more);
        completeList(*source, progress);
        at(0, StepState::Done);
        std::vector<std::wstring> files;
        for (auto& u : order.updates) files.push_back(u.file);
        noteUpdates(files, false, progress);

        const auto had = source->history().rows();
        source->beforeMove = [&](const FileMap& have) { markMoving(*source, have, losses); half = true; };
        auto whole = [&] {
            if (!half) return;
            try { markStaged(*source, true, losses, progress); half = false; }
            catch (const Cancelled&) { half = false; throw; }
            catch (const std::exception& e) { if (progress.log) progress.log(L"The temporary folder will be staged again: " + oneLine(e)); }
        };
        auto add = [&](size_t i) {
            auto& update = order.updates[steps[i].of];
            const auto line = lineOf(update);
            for (;;) {
                begin(i);
                // Its file was deleted or cannot be reached, but it is in the folder
                if (std::ranges::any_of(had, [&](auto& row) { return same(row.source, update.file); }) && !whyUnreadable(update.file).empty()) return failed.erase(i), in.push_back(update.file), at(i, StepState::Done);
                markWimMade(*source, L"");                // no WIM has this update yet
                const auto partly = std::exchange(source->unlisted, 0);            // of the try before. This one can complete it
                bool inTheWay = false;
                adding = true;
                try {
                    addPackage(update.file, *source, progress);
                    adding = false;
                    whole();
                    failed.erase(i);
                    in.push_back(update.file);
                    return at(i, StepState::Done);
                }
                catch (const Cancelled&) {
                    source->unlisted += partly;
                    if (!source->unlisted) whole();
                    throw;
                }
                catch (const std::exception& e) {
                    inTheWay = dynamic_cast<const InTheWay*>(&e) != nullptr;
                    failed[i] = {line, oneLine(e)};
                }
                adding = false;
                source->unlisted += partly;
                const bool complete = !source->unlisted;
                if (complete) whole();
                const auto why = failed[i].why;
                if (progress.log) progress.log(L"Not added: " + update.file + L": " + why);
                at(i, StepState::Failed);
                if (!inTheWay && !complete) {
                    failed.erase(i);
                    throw Error("The temporary folder is not whole any more, and will be staged again: only a part of " + utf8(line) + " was added. " + utf8(why));
                }
                const bool checkpoint = isKnownCheckpoint(update.kb);
                if (!inTheWay && !checkpoint) return;
                const auto answer = ask({line + (complete ? L" could not be added. Try again?" : L" was added only in part. Try again?"),
                    why + (complete ? L"" : L"\n\nIf you stop now, the temporary folder has to be made again.") + (complete && checkpoint ? L"\n\nThe updates after it build on this one. Without it, many of their files are left out." : L""), true, complete});
                if (answer.kind == Answer::Retry) continue;
                if (answer.kind == Answer::Yes && complete) return;
                throw Cancelled{};
            }
        };
        for (size_t i = 1; i < steps.size(); i++) {
            auto& step = steps[i];
            if (step.kind == StepKind::Drop) {
                auto& old = order.old[step.of];
                if (same(old.path, source->root())) { begin(i); at(i, StepState::Done); continue; }
                begin(i);
                try {
                    // The look was some time ago, and another window can have used it since
                    for (auto& t : tempFolders(order.work)) if (same(t.path, old.path) && t.used != old.used) throw Error("It was used meanwhile.");
                    dropTemp(order.work, old.path, progress);
                    at(i, StepState::Done);
                }
                catch (const std::exception& e) {
                    r.remarks.push_back(old.name + L" was not deleted: " + oneLine(e));
                    at(i, StepState::Failed);
                }
            }
            if (step.kind == StepKind::Add) add(i);
            if (step.kind == StepKind::Check) {
                while (!failed.empty()) {
                    std::wstring text;
                    std::vector<size_t> again;
                    for (auto& [n, f] : failed) text += (text.empty() ? L"" : L"\n") + f.what + L": " + f.why, again.push_back(n);
                    const auto answer = ask({failed.size() == 1 ? L"One update could not be added. Build the WIM without it?" : std::to_wstring(failed.size()) + L" updates could not be added. Build the WIM without them?", text, true, true});
                    if (answer.kind == Answer::Yes) break;
                    if (answer.kind == Answer::No) throw Cancelled{};
                    for (auto n : again) add(n);
                    // Others were added without what came in just now, and may have gaps for that. What is complete is passed over
                    const auto listed = source->history().rows();
                    for (size_t n = again[0] + 1; n < i; n++) if (steps[n].kind == StepKind::Add && std::ranges::find(again, n) == again.end())
                        if (std::ranges::any_of(listed, [&](auto& row) { return row.skipped && same(row.source, order.updates[steps[n].of].file); })) add(n);
                }
                for (auto& [n, f] : failed) left.push_back(f.what + L" was not added");
                for (auto& row : source->history().rows()) if (row.skipped)
                    r.remarks.push_back(left.emplace_back((row.edition.empty() ? fileOf(row.source) : row.edition) + L": " + std::to_wstring(row.skipped) + (row.skipped == 1 ? L" file was" : L" files were") + L" left out, because older versions that they build on are not in this image"));
                begin(i);
                // They could not be written down, so checkStore does not know of them
                if (half && !losses.empty()) throw Error("Files were missing in the temporary folder, so it will be staged again. Press Process again.");
                auto missing = checkStore(*source, progress);
                if (!missing.empty()) {
                    std::wstring text;
                    for (auto& m : missing) text += (text.empty() ? L"" : L"\n") + m;
                    r.remarks.insert(r.remarks.end(), missing.begin(), missing.end());
                    left.insert(left.end(), missing.begin(), missing.end());
                    if (!ask({L"The WinSxS folder is not complete. Build the WIM all the same?", text})) throw Cancelled{};
                }
                at(i, missing.empty() ? StepState::Done : StepState::Failed);
            }
            if (step.kind == StepKind::Build) {
                begin(i);
                bool checking = false;
                progress.step = [&](const std::wstring& what, uint64_t done, uint64_t total) {
                    if (!checking && what == L"Checking the WIM") {                // Wim::verify says so
                        checking = true;
                        at(i, StepState::Done);
                        at(now = i + 1, StepState::Running);
                    }
                    if (oldStep) oldStep(what, done, total);
                };
                r.wim = buildWimTo(*source, order.wim, progress, replace, madeOf(*source, order.image, order.edition, L"WinSxSForge " + wide(FORGE_VERSION_TEXT)));
                progress.step = oldStep;
                if (!checking) at(i, StepState::Done), at(now = i + 1, StepState::Running);
                at(i + 1, StepState::Done);
                break;
            }
        }
        r.bytes = sizeOf(r.wim);
        r.end = BuildResult::End::Made;
        // From here on the WIM is there, whatever else goes wrong
        if (r.wim != order.wim) r.remarks.push_back(L"There is another " + fileOf(order.wim) + L", which was not replaced. The new WIM is " + fileOf(r.wim));
        const auto text = listPath(r.wim);
        try {
            auto list = listOf(r.wim);
            if (!list) throw Error("The WIM does not say what is in it.");
            list->later = false, list->left = left, list->updates.clear();
            // The WIM is made, so Stop only leaves the checksum out
            Progress sum;
            sum.step = [&](const std::wstring&, uint64_t done, uint64_t total) { progress.check(); if (progress.step) progress.step(L"Checksum of the WIM", done, total); };
            try { list->sha256 = wide(sha256File(r.wim, &sum)); }
            catch (const Cancelled&) { r.remarks.push_back(L"The list of patches has no checksum of the WIM, because you stopped."); }
            for (auto& row : source->history().rows()) if (isUpdateName(row.source)) list->updates.push_back(listLine(row, order.updates));
            writeList(text, listText(*list, r.wim));
        }
        catch (const std::exception& e) {
            r.remarks.push_back(L"The list of patches was not written beside the WIM: " + oneLine(e));
            // One that is there is of the WIM before
            try { if (listedWim(text)) DeleteFileW(longPath(text).c_str()); } catch (const Error&) {}
        }
        try { markWimMade(*source, r.wim); }
        catch (const std::exception& e) { r.remarks.push_back(L"The temporary folder does not know that its WIM was made: " + oneLine(e)); }
        catch (const Cancelled&) {}
        try {
            std::wstring gone;
            for (auto& name : dropDownloads(order.downloads, order.downloadDays, files, progress)) gone += (gone.empty() ? L"" : L", ") + name;
            if (!gone.empty()) r.remarks.push_back(L"Deleted from the downloads folder, not used for " + std::to_wstring(order.downloadDays) + L" days: " + gone);
        }
        catch (const Cancelled&) {}
    }
    catch (const Cancelled&) {
        r.end = BuildResult::End::Stopped;
        r.main = L"Stopped. No new WIM was made.";
        if (source && (source->unlisted || half)) r.remarks.push_back(losses.empty() ? L"The temporary folder is not whole any more, and will be staged again." : L"Files were missing in the temporary folder, so it will be staged again.");
    }
    catch (const std::exception& e) {
        r.end = BuildResult::End::Failed;
        r.main = L"No new WIM was made. " + wide(e.what());
        at(now, StepState::Failed);
    }
    std::vector<std::wstring> without;
    for (auto& [n, f] : failed) without.push_back(f.what + L" was not added: " + f.why);
    if (!lost.empty() && !present(joinPath(before, L"builds.csv"))) r.remarks.push_back(L"The temporary folder from before was deleted. These updates were in it, and are not on the list: " + lost + L". Add their files if the WIM needs them.");
    r.remarks.insert(r.remarks.begin(), without.begin(), without.end());
    try {
        if (!source) {                                    // it never came to look
            r.in = order.in;
            // Not made anew yet: what was taken off is still in it
            for (auto& t : tempFolders(order.work)) if (t.staged && same(t.path, order.fresh)) r.temp = t.path;
        }
        else if (!source->unlisted) {                     // only what is or was on the list: what is in the folder besides was not taken off by the user
            for (auto& row : source->history().rows()) if (std::ranges::any_of(order.in, [&](auto& f) { return same(f, row.source); }) || std::ranges::any_of(order.updates, [&](auto& u) { return same(u.file, row.source); })) in.push_back(row.source);
            for (auto& f : in) if (std::ranges::none_of(r.in, [&](auto& other) { return same(other, f); })) r.in.push_back(f);
        }
        else {
            r.temp.clear();
            try { markStaged(*source, false); }
            catch (const std::exception& e) { r.remarks.push_back(L"The temporary folder is not whole any more. Delete it on Home, because it could not be marked: " + oneLine(e)); }
        }
        source.reset();
        for (auto& t : tempFolders(order.work)) if (same(t.path, r.temp)) {
            r.staged = t.bytes;
            if (!t.staged) { r.temp.clear(); break; }     // its list is damaged
            r.checkpoint = std::ranges::any_of(History(t.path).rows(), [](auto& row) { return same(row.edition, kCheckpointKb); });
        }
    }
    catch (const std::exception&) { r.temp.clear(); }     // not known what is in it
    if (r.temp.empty()) r.in.clear(), r.staged = 0;       // it is staged again
    r.milliseconds = GetTickCount64() - begun;
    return r;
}

namespace {

struct OldWim { std::wstring path, id, made, keep; };       // keep: why it is still needed, "" if the new one has all that it has

// Older by the time when it was made, which a copy keeps. Another version or edition of Windows is another WIM
std::vector<OldWim> olderWims(const std::wstring& dir, const std::wstring& exclude, const WimList& current) {
    std::vector<OldWim> found;
    for (auto& w : wimsIn(dir)) {
        if (same(w.path, exclude)) continue;
        try {
            const auto info = listOf(w.path);
            if (!info || !same(info->edition, current.edition) || info->made >= current.made) continue;
            std::wstring keep = info->build == current.build ? L"" : L"was made from an image of another build, " + info->build;
            for (auto& u : info->updates) if (keep.empty() && !std::ranges::count(current.updates, u)) keep = L"has " + u + L", which the new one does not have";
            found.push_back({w.path, info->id, info->made, keep});
        }
        catch (const std::exception&) {}                  // unreadable or not ours: leave untouched
    }
    return found;
}

constexpr const wchar_t* kWinpeScriptName = L"Repair-OfflineWinPE.ps1";
constexpr const char* kWinpeScriptHeader = "# WinSxSForge WinPE offline repair helper";

bool isOurWinpeScript(const std::wstring& file) {
    if (!present(file)) return true;
    try {
        auto data = readFile(file);
        return std::string_view(reinterpret_cast<const char*>(data.data()), data.size()).starts_with(kWinpeScriptHeader);
    }
    catch (const Error&) { return false; }
}

}

Copied runCopy(const std::wstring& wim, const std::wstring& dir, Progress& progress, const Ask& answer, bool list, const std::function<void()>& still, bool retire, bool winpeScript, const std::function<bool(const std::wstring&)>& bin) {
    // A question can stay open for hours. Afterwards another drive can be there
    auto ask = [&](const Question& q) { const bool yes = !!answer(q); if (yes && still) still(); return yes; };
    if (still) still();
    if (!present(wim)) throw Error("This WIM is not there any more: " + utf8(wim));
    if (same(folderOf(wim), dir)) throw Error("The WIM is in this folder already. Choose another one.");
    requireNotTemporary(dir);
    dropLeftWims(dir);                                    // before the space is counted
    const auto free = freeSpace(dir);
    if (auto why = copyProblem(fileSystemOf(dir), sizeOf(wim), free ? *free : UINT64_MAX); !why.empty()) throw Error(why);
    if (const auto who = whoMayChange(dir); !who.empty() && !ask({who + L" can change files in this folder. Copy the WIM there all the same?",
        dir + L"\n\nAnyone who gets there could replace the WIM, and Windows would then be repaired with files that are not Microsoft's. If this is a share, its own rights can be stricter or not: they cannot be seen from here."})) return {joinPath(dir, fileOf(wim)), true};
    const auto to = joinPath(dir, fileOf(wim)), text = listPath(to), beside = listPath(wim);
    Copied done;
    std::optional<WimList> known;
    std::wstring why = L"This WIM does not say what is in it.";
    try { known = listOf(wim); }
    catch (const std::exception& e) { why = oneLine(e); }
    if (list && !known) list = false, done.remark = L"There is no list of patches: " + why;
    bool unread = false;
    auto idIn = [&](const std::wstring& file) -> std::optional<std::wstring> { try { return listedWim(file); } catch (const Error&) { unread = true; return {}; } };              // one that cannot be read is not known to be ours
    const auto old = idIn(text);
    const std::wstring cannot = unread ? fileOf(text) + L" cannot be read, so it is not known which WIM it is about." : L"";
    auto toRetire = retire && known ? olderWims(dir, to, *known) : std::vector<OldWim>{};
    std::wstring kept;                                    // said after the copy
    std::erase_if(toRetire, [&](auto& o) { if (!o.keep.empty()) kept += L" " + fileOf(o.path) + L" stays: it " + o.keep + L"."; return !o.keep.empty(); });
    // stale: a list of this program that is about another WIM. It must not stay beside this one
    const bool there = present(to), listThere = present(text), stale = old && (!known || *old != known->id);
    if (there || (list && listThere) || stale) {
        const bool both = there && list && listThere;
        Question q{both ? L"There are already files of these names. Replace them?" : there || list ? L"There is already a file of this name. Replace it?" : L"There is a list of patches of another WIM. Delete it?"};
        if (there) q.more = to;
        if (list && listThere) q.more += (there ? L"\n" : L"") + text;
        if (!q.more.empty()) q.more += both ? L"\n\nThey stay as they are until the copies are complete and compared." : L"\n\nIt stays as it is until the copy is complete and compared.";
        if (list && listThere && !old) q.more += L"\n\n" + (cannot.empty() ? fileOf(text) + L" was not written by this program." : cannot);
        if (!list && stale) q.more += (there ? L"\n\n" : L"") + text + L" is the list of patches of another WIM, so it is deleted.";
        if (!ask(q)) return {to, true};
    }
    // Shares and USB sticks have no Recycle Bin
    const bool toBin = bin && GetDriveTypeW(joinPath(volumeOf(dir), L"").c_str()) == DRIVE_FIXED;
    if (!toRetire.empty()) {
        Question q{toRetire.size() == 1 ? L"Remove this older WIM after the copy?" : L"Remove these " + std::to_wstring(toRetire.size()) + L" older WIMs after the copy?"};
        for (auto& o : toRetire) q.more += (q.more.empty() ? L"" : L"\n") + o.path + L" (made " + o.made + L")";
        q.more += std::wstring(L"\n\nThis is done only when the new copy is complete and compared. ") + (toBin ? L"What is removed goes to the Recycle Bin." : L"What is removed is deleted for good, because there is no Recycle Bin there.") + L" With No the new WIM is copied, and nothing is removed.";
        if (!ask(q)) toRetire.clear();
    }
    done.file = copyChecked(wim, dir, progress, there, still);
    // The WIM is there now, whatever becomes of its list, helper script, or retiring older WIMs
    if (list) try {
        WorkFolder work(true);
        auto from = beside;
        if (idIn(beside) != known->id) writeList(from = joinPath(work.path, fileOf(text)), listText(*known, wim));
        done.list = copyChecked(from, dir, progress, listThere, still);
    }
    catch (const Cancelled&) { done.remark = L"The list of patches was not copied, because you stopped."; }
    catch (const std::exception& e) { done.remark = L"The list of patches was not copied: " + oneLine(e); }
    if (!list && !cannot.empty()) done.remark += (done.remark.empty() ? L"" : L" ") + cannot + L" It stays there.";
    auto drop = [&](const std::wstring& file) {
        try { if (still) still(); }
        catch (const Error&) { return false; }
        return DeleteFileW(longPath(file).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    };
    if (stale && done.list.empty() && !drop(text)) done.remark += (done.remark.empty() ? L"" : L" ") + fileOf(text) + L" there is of another WIM, and could not be deleted.";
    if (winpeScript) try {
        if (still) still();
        const auto scriptPath = joinPath(dir, kWinpeScriptName);
        if (!isOurWinpeScript(scriptPath)) done.remark += (done.remark.empty() ? L"" : L" ") + std::wstring(kWinpeScriptName) + L" there was not written by this program, so it stays as it is.";
        else {
            const auto temp = scriptPath + kPart;
            writeFlushed(temp, winpeRepairScript());
            if (DWORD err = moveFile(temp, scriptPath, MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(longPath(temp).c_str());
                throw Error(errorText("Cannot write", scriptPath, err));
            }
            done.script = scriptPath;
        }
    }
    catch (const std::exception& e) { done.remark += (done.remark.empty() ? L"" : L" ") + std::wstring(kWinpeScriptName) + L" was not written: " + oneLine(e); }
    auto say = [&](const std::wstring& text) { done.remark += (done.remark.empty() ? L"" : L" ") + text; };
    if (!kept.empty()) say(kept.substr(1));
    // false: for good, though the disk has a Recycle Bin
    auto remove = [&](const std::wstring& file) {
        if (still) still();
        if (toBin) return bin(file);
        if (!DeleteFileW(longPath(file).c_str())) throw Error(errorText("Cannot delete", file, GetLastError()));
        return true;
    };
    for (auto& o : toRetire) {
        bool gone = false;
        try {
            progress.check();
            // The copy took minutes: meanwhile another WIM can have this name
            if (const auto now = listOf(o.path); !now || now->id != o.id) throw Error("It is another WIM now.");
            const bool as = remove(o.path);
            gone = true;
            done.retired.push_back(o.path);
            if (!as) say(fileOf(o.path) + L" was deleted for good, because the Recycle Bin has no room for that much.");
            if (const auto its = listPath(o.path); listedWim(its) == o.id) remove(its);
        }
        catch (const Cancelled&) { say(fileOf(o.path) + (gone ? L" was removed, but not its list of patches." : L" was not removed.")); }
        catch (const std::exception& e) { say(fileOf(o.path) + (gone ? L" was removed, but not its list of patches: " : L" was not removed: ") + oneLine(e)); }
    }
    return done;
}

void renameImage(const std::wstring& from, const std::wstring& to) { if (auto e = moveFile(from, to)) throw Error(errorText("Cannot rename", from, e)); }

std::vector<std::wstring> dropDownloads(const std::wstring& dir, int days, const std::vector<std::wstring>& keep, Progress& progress) {
    std::vector<std::wstring> gone;
    if (dir.empty() || days <= 0) return gone;
    auto ours = [&](const std::wstring& in) { return same(in, dir) || (same(folderOf(in), dir) && isUpdatesFolder(fileOf(in))); };
    const auto limit = nowTime() - days * 864'000'000'000;
    std::lock_guard lock(ownLock);
    try {
        auto list = readOwn();
        const auto before = list.size();
        std::erase_if(list, [&](const Own& o) {
            if (o.used > limit || !ours(folderOf(o.file)) || std::ranges::any_of(keep, [&](auto& k) { return same(k, o.file); })) return false;
            progress.check();
            const bool ok = DeleteFileW(longPath(o.file).c_str());
            const auto error = GetLastError();
            if (!ok && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) return true;                // the user has deleted it
            if (progress.log) progress.log(ok ? L"Deleted, not used for " + std::to_wstring(days) + L" days: " + o.file : wide(errorText("Cannot delete", o.file, error)));
            if (ok) gone.push_back(fileOf(o.file));
            return ok;
        });
        if (list.size() != before) writeOwn(list);
    }
    catch (const Error& e) { if (progress.log) progress.log(L"The list of downloads: " + wide(e.what())); }           // nothing is deleted that is not on it
    return gone;
}

void noteCheckpoint(const std::wstring& fileName, Progress& progress) {
    std::lock_guard lock(ownLock);
    try {
        auto text = loadList(L"checkpoints.txt");
        std::set<std::wstring> entries;
        for (size_t at = 0; at < text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            auto line = wide(std::string_view(text).substr(at, end - at));
            while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
            if (!line.empty()) entries.insert(line);
            at = end + 1;
        }
        auto lowerOf = [](std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; };
        const auto base = lowerOf(fileOf(fileName));
        const size_t before = entries.size();
        if (!base.empty()) entries.insert(base);
        static const std::wregex kbRe(LR"(kb\d{6,8})", std::regex::icase);
        std::wsmatch m;
        if (std::regex_search(base, m, kbRe)) entries.insert(lowerOf(m[0].str()));
        if (entries.size() == before) return;
        std::string out;
        for (auto& e : entries) out += utf8(e) + "\n";
        saveList(L"checkpoints.txt", out);
    }
    catch (const std::exception& e) { if (progress.log) progress.log(L"The list of checkpoints: " + wide(e.what())); }
}

std::vector<std::wstring> sxsNetFx3In(const std::wstring& dir) {
    std::vector<std::wstring> found;
    if (dir.empty()) return found;
    const std::wstring pattern = dir.starts_with(L"\\\\.\\") ? joinPath(dir, L"*.cab") : longPath(joinPath(dir, L"*.cab"));
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return found;
    do {
        if (d.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        std::wstring low = d.cFileName;
        for (auto& c : low) c = (wchar_t)towlower(c);
        if (low.find(L"netfx3-ondemand-package") == low.npos) continue;
        // Neutral (~~.cab) or en-us (~en-us~.cab) only; skip other language resource CABs
        if (low.ends_with(L"~~.cab") || low.find(L"~en-us~") != low.npos) found.push_back(joinPath(dir, d.cFileName));
    } while (FindNextFileW(h, &d));
    FindClose(h);
    std::ranges::sort(found);
    return found;
}

std::vector<std::wstring> extractIsoNetFx3(const std::wstring& isoPath, const std::wstring& destDir, Progress& progress) {
    progress.check();
    MountedIso iso(isoPath);
    const auto sxs = iso.sxsDir();
    if (sxs.empty()) return {};
    const auto cabs = sxsNetFx3In(sxs);
    if (cabs.empty()) return {};
    makeDirs(destDir);
    std::vector<std::wstring> out;
    for (auto& src : cabs) {
        progress.check();
        const auto dst = joinPath(destDir, fileOf(src));
        WIN32_FILE_ATTRIBUTE_DATA sa{}, da{};
        const bool sameSize = GetFileAttributesExW(src.c_str(), GetFileExInfoStandard, &sa) &&
            GetFileAttributesExW(longPath(dst).c_str(), GetFileExInfoStandard, &da) &&
            sa.nFileSizeHigh == da.nFileSizeHigh && sa.nFileSizeLow == da.nFileSizeLow;
        if (!sameSize) {
            if (progress.log) progress.log(L"Copying .NET 3.5 package from ISO: " + fileOf(src));
            const auto temp = dst + kPart;
            if (!CopyFileW(src.c_str(), longPath(temp).c_str(), FALSE)) throw Error(errorText("Cannot copy", src, GetLastError()));
            SetFileAttributesW(longPath(temp).c_str(), FILE_ATTRIBUTE_NORMAL);
            if (DWORD err = moveFile(temp, dst, MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(longPath(temp).c_str());
                throw Error(errorText("Cannot put in place", dst, err));
            }
        }
        out.push_back(dst);
    }
    return out;
}

void noteUpdates(const std::vector<std::wstring>& files, bool mine, Progress& progress) {
    std::lock_guard lock(ownLock);
    try {
        auto list = readOwn();
        bool changed = false;
        for (auto& f : files) {
            auto old = std::ranges::find_if(list, [&](auto& o) { return same(o.file, f); });
            if (old != list.end()) old->used = nowTime(), changed = true;
            else if (mine) list.push_back({nowTime(), f}), changed = true;
        }
        if (changed) writeOwn(list);
    }
    catch (const std::exception& e) { if (progress.log) progress.log(L"The list of downloads: " + wide(e.what())); }  // the file then counts as the user's
}

std::vector<OnDisk> downloadsIn(const Downloads& where) {
    const auto good = goodOnes();
    std::vector<OnDisk> files;
    for (auto& dir : {where.dir, where.root}) for (auto& f : filesIn(dir, isUpdateName)) {
        const auto path = joinPath(dir, f.name);
        const auto line = noteOf(good, path);
        files.push_back({path, isGood(line), line ? line->of : std::vector<PartOf>()});
    }
    return files;
}

void noteVerified(const std::wstring& file, bool good, Progress& progress, const PartOf& of, const std::string& hash) {
    std::lock_guard lock(ownLock);
    try {
        auto list = readGood();
        Good now{0, 0, file, {}, hash};
        if (const auto before = noteOf(list, file)) now.of = before->of;
        if (!of.kb.empty()) std::erase_if(now.of, [&](auto& o) { return o.kb == of.kb; }), now.of.push_back(of);
        std::erase_if(list, [&](auto& g) { return same(g.path, file) || (same(folderOf(g.path), folderOf(file)) && GetFileAttributesW(longPath(g.path).c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND); });
        const bool there = sizeAndTime(file, now.size, now.written);
        if (!good) now.size = 0, now.written = 0, now.hash.clear();
        if (there && (good || !now.of.empty())) list.push_back(now);
        writeGood(list);
    }
    catch (const std::exception& e) { if (progress.log) progress.log(L"The list of verified files: " + wide(e.what())); }
}

namespace {

// The catalog can change what an update is made of. files: those that it has now
void noteFiles(const std::wstring& kb, std::span<const CatalogFile> files, Progress& progress) {
    std::lock_guard lock(ownLock);
    try {
        auto list = readGood();
        bool changed = false;
        for (auto& g : list) for (size_t i = g.of.size(); i--;) if (auto& o = g.of[i]; o.kb == kb) {
            const bool still = std::ranges::any_of(files, [&](auto& f) { return same(f.name, fileOf(g.path)) || (!g.hash.empty() && same(wide(g.hash), wide(hashOf(f)))); });
            if (still && o.files == files.size()) continue;
            changed = true;
            if (still) o.files = files.size();
            else g.of.erase(g.of.begin() + i);
        }
        if (!changed) return;
        std::erase_if(list, [](auto& g) { return !g.written && g.of.empty(); });
        writeGood(list);
    }
    catch (const std::exception& e) { if (progress.log) progress.log(L"The list of verified files: " + wide(e.what())); }
}

}

std::vector<std::wstring> filesInFolders(const std::wstring& work, Progress& progress) {
    std::vector<std::wstring> files;
    auto tried = [&](auto what) {
        try { what(); }
        catch (const std::exception& e) { if (progress.log) progress.log(L"What the temporary folders are made of: " + wide(e.what())); }
    };
    tried([&] { for (auto& t : tempFolders(work)) tried([&] {
        if (t.unread) throw Error("The list of " + utf8(t.path) + " cannot be read now.");      // History would try for ten seconds
        for (auto& row : History(t.path).rows()) files.push_back(row.source);
    }); });
    return files;
}

std::vector<std::wstring> duplicatesIn(const Downloads& where, const std::vector<std::wstring>& keep, Progress& progress) {
    struct File : Found { std::wstring path; };
    std::vector<File> files;
    for (auto& dir : {isLink(where.dir) ? L"" : where.dir, where.root}) for (auto& f : filesIn(dir, isUpdateName)) files.push_back({f, joinPath(dir, f.name)});       // a link can lead to root: each file would be its own duplicate
    auto kept = [&](const File& f) { return std::ranges::any_of(keep, [&](auto& k) { return same(k, f.path); }); };
    // The one that stays comes first: one on the list, then one with the name that the catalog gives it. Of two that are alike, the one in where.dir
    std::ranges::stable_sort(files, {}, [&](const File& f) { return std::tuple(f.size, !kept(f), !isCatalogName(f.name), f.name.size(), f.name); });
    std::vector<std::wstring> twins;
    for (size_t i = 0, end; i < files.size(); i = end) {
        for (end = i + 1; end < files.size() && files[end].size == files[i].size;) end++;
        if (end - i < 2) continue;
        std::map<std::string, std::vector<std::wstring>> alike;
        for (size_t n = i; n < end; n++) {
            const auto& path = files[n].path;
            auto& all = alike[sha256File(path, &progress)];
            all.push_back(path);
            if (all.size() > 1 && !kept(files[n])) twins.push_back(path);
        }
        // What is known of one is true for all with its content. It must not go with the file that goes
        for (auto& [hash, all] : alike) if (all.size() > 1) {
            const auto known = goodOnes();
            for (auto& from : all) if (const auto g = noteOf(known, from); isGood(g) && !g->hash.empty() && !g->of.empty())
                for (auto& to : all) if (to != from) for (auto& of : g->of) noteVerified(to, true, progress, of, g->hash);
        }
    }
    std::ranges::sort(twins);
    return twins;
}

std::pair<std::wstring, std::wstring> barText(const RowProgress& p) {
    const auto percent = p.total ? std::to_wstring((int)(std::min(p.done, p.total) * 100.0 / p.total)) + L" %" : L"";
    wchar_t speed[32];
    swprintf(speed, std::size(speed), L"%.1f MB/s", p.speed / 1048576.0);
    switch (p.stage) {
    case Stage::Waiting: return {L"Waiting", L""};
    case Stage::Retrying: return {kTryingAgain, percent};
    case Stage::Downloading: return {p.speed ? speed : L"Downloading", percent};
    case Stage::Verifying: return {L"Verifying", percent};
    case Stage::Done: return {L"Done", L""};
    case Stage::Failed: return {p.why, L""};
    default: return {L"Stopped", L""};
    }
}

uint64_t Speed::at(uint64_t now, uint64_t bytes) {
    if (!seen_.empty() && bytes < seen_.back().second) seen_.clear();          // another file
    seen_.push_back({now, bytes});
    while (seen_.front().first + 3000 < now) seen_.pop_front();
    const auto lasted = now - seen_.front().first;
    return lasted < 500 ? 0 : (bytes - seen_.front().second) * 1000 / lasted;
}

std::vector<Fetched> fetchRows(const std::vector<Wanted>& all, const Downloads& where, Fetch kind, Board& board, Progress& progress, const Downloader& net) {
    const auto& dir = where.dir;
    for (auto& w : all) board.set(w.entry.kb, {});
    if (kind == Fetch::Get) {
        requireNotTemporary(dir);
        makeDirs(dir);
        uint64_t need = 0;
        // The size in the catalog is that of all its files. A damaged file is replaced only if it has the name of the catalog, which ends with a checksum
        for (auto& w : all) if (w.path.empty() || (w.damaged && !(same(folderOf(w.path), dir) && isCatalogName(w.path)))) need += w.entry.size;
        const auto free = freeSpace(dir);
        if (free && *free < need) throw Error("There is not enough space for the downloads in " + utf8(dir) + ": " + utf8(sizeText(need)) + " needed, " + utf8(sizeText(*free)) + " free.");
    }
    std::vector<Fetched> results(all.size());
    std::mutex lock;                                      // of names and the log
    std::unordered_map<std::wstring, std::mutex, NoCaseHash, NoCaseEqual> names;             // two updates can need the same file
    std::atomic<size_t> next = 0, working = 0;
    std::exception_ptr busy;                              // the catalog asks to wait: then nobody asks again

    auto fetch = [&](const Wanted& w, Fetched& r, Progress& mine) {
        std::wstring loading;                             // the file that is downloaded now
        uint64_t before = 0;                              // bytes of the files that are done
        Speed speed;
        mine.step = [&](const std::wstring& what, uint64_t done, uint64_t total) {
            const bool lost = what == kTryingAgain;
            if (lost || what == loading) board.set(w.entry.kb, {lost ? Stage::Retrying : Stage::Downloading, before + done, std::max(w.entry.size, before + total), speed.at(GetTickCount64(), before + done)});
            else board.set(w.entry.kb, {Stage::Verifying, done, total});
        };
        { std::lock_guard l(lock); if (busy) std::rethrow_exception(busy); }
        std::vector<CatalogFile> files;
        try { files = net.files(w.entry, mine); }
        catch (const CatalogBusy&) { std::lock_guard l(lock); busy = std::current_exception(); throw; }
        const PartOf part{w.entry.kb, ownFiles(w.entry, files)};
        const auto others = files.size() - part.files;    // they come first
        const auto earlier = goodOnes();
        noteFiles(part.kb, std::span(files).subspan(others), mine);
        auto there = w.more;
        if (!w.path.empty()) there.insert(there.begin(), w.path);
        if (kind == Fetch::Check) {
            std::set<const CatalogFile*> whole;
            std::wstring left;                            // good, but not of this update any more
            for (auto& path : there) {
                mine.check();
                const CatalogFile* is = nullptr;          // by its name, else by its content
                bool kin = false;
                for (auto& f : files) if (same(f.name, fileOf(path))) is = &f;
                if (is) kin = true, is = hasRightHash(path, *is, mine) ? is : nullptr;
                else for (size_t i = others; i < files.size() && !is; i++) {
                    if (!same(fs::path(path).extension().wstring(), fs::path(files[i].name).extension().wstring())) continue;
                    kin = true;
                    if (hasRightHash(path, files[i], mine)) is = &files[i];
                }
                if (const auto g = is ? nullptr : noteOf(earlier, path); g && !g->hash.empty() && same(wide(g->hash.size() == 40 ? sha1File(path, &mine) : sha256File(path, &mine)), wide(g->hash))) {
                    left += (left.empty() ? L"" : L", ") + fileOf(path);
                    r.files.push_back(path);
                    continue;
                }
                if (!kin) throw Error("This is another kind of file than the one of the catalog, so its checksum cannot be compared.");
                noteVerified(path, is != nullptr, mine, is && (size_t)(is - files.data()) >= others ? part : PartOf{}, is ? hashOf(*is) : "");
                if (is) r.files.push_back(path), whole.insert(is);
                else r.damaged = true;
            }
            if (r.damaged) throw Error("The file is damaged: its checksum is not the one of the catalog. Download it again.");
            if (!left.empty() && mine.log) mine.log(w.entry.kb + L" no longer has these files: " + left);
            if (!left.empty() && whole.size() < part.files) throw Error("The catalog has changed this update. " + utf8(left) + " is good, but no longer belongs to it. Download gets the files that it has now.");
            return;
        }
        for (auto& f : files) {
            const bool own = (size_t)(&f - files.data()) >= others;
            if (!own) noteCheckpoint(f.name, mine);
            const auto of = own ? part : PartOf{};
            std::mutex* one;
            { std::lock_guard l(lock); one = &names[f.name]; }
            std::lock_guard alone(*one);
            mine.check();
            const auto target = joinPath(dir, f.name);
            const bool was = present(target);
            std::vector<std::wstring> copies{target};     // any good one will do. w.path can have a name of its own
            if (own) copies.insert(copies.end(), there.begin(), there.end());
            if (!where.root.empty()) copies.push_back(joinPath(where.root, f.name));
            std::erase_if(copies, [](auto& c) { return !present(c); });
            const auto known = goodOnes();
            auto good = std::ranges::find_if(copies, [&](auto& c) { const auto g = noteOf(known, c); return isGood(g) && (g->hash.empty() ? same(fileOf(c), f.name) : same(wide(g->hash), wide(hashOf(f)))); });          // the good one of another file is not this one
            if (good == copies.end()) good = std::ranges::find_if(copies, [&](auto& c) {
                try { return hasRightHash(c, f, mine); }
                catch (const Error& e) { if (mine.log) mine.log(wide(e.what())); return false; }      // open in another program: another copy can do, or a new one
            });
            if (good != copies.end()) {
                const auto& file = *good;
                noteVerified(file, true, mine, of, hashOf(f));
                noteUpdates({file}, false, mine);
                r.files.push_back(file);
                before += sizeOf(file);
                continue;
            }
            loading = f.name;
            r.files.push_back(net.get(f, dir, mine));
            loading.clear();
            noteVerified(r.files.back(), true, mine, of, hashOf(f));
            noteUpdates({r.files.back()}, !was, mine);
            before += sizeOf(r.files.back());
        }
    };
    auto work = [&](Progress& mine) {
        for (size_t i; !mine.cancel && (i = next++) < all.size();) {
            const auto& kb = all[i].entry.kb;
            try {
                fetch(all[i], results[i], mine);
                board.set(kb, {Stage::Done});
            }
            catch (const Cancelled&) { break; }
            catch (const std::exception& e) {
                results[i].why = oneLine(e);
                board.set(kb, {Stage::Failed, 0, 0, 0, results[i].why});
                if (mine.log) mine.log(kb + L": " + results[i].why);
            }
        }
        working--;
    };
    Progress own[3];                                      // one for each thread, so that each update has a bar of its own
    {
        std::vector<std::jthread> threads;
        for (size_t i = 0; i < std::min(std::size(own), all.size()); i++) {
            if (progress.log) own[i].log = [&](const std::wstring& text) { std::lock_guard l(lock); progress.log(text); };
            working++;
            threads.emplace_back(work, std::ref(own[i]));
        }
        while (working) {
            if (progress.cancel) for (auto& p : own) p.cancel = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    if (progress.cancel) for (auto& [kb, p] : board.all()) if (p.stage != Stage::Done && p.stage != Stage::Failed) board.set(kb, {Stage::Stopped});
    progress.check();
    return results;
}

std::vector<WimFile> wimsIn(const std::wstring& dir) {
    std::vector<WimFile> wims;
    for (auto& f : filesIn(dir, [](auto& n) { return endsWith(n, L".wim"); })) wims.push_back({joinPath(dir, f.name), f.size, f.written});
    std::ranges::sort(wims, std::greater(), &WimFile::written);
    return wims;
}

std::wstring whatIsIn(const std::wstring& file, Progress& progress) {
    try {
        Wim wim(file, progress);
        return wim.images().size() == 1 && wim.name(1) == kRepairImage ? wim.description(1) : L"";
    }
    catch (const Error& e) { if (progress.log) progress.log(L"What the WIM is made of cannot be read: " + wide(e.what())); }
    return L"";
}

namespace {

struct NoMessages {                                       // of Windows, about a card reader without a card
    DWORD old = 0;
    NoMessages() { SetThreadErrorMode(SEM_FAILCRITICALERRORS, &old); }
    ~NoMessages() { SetThreadErrorMode(old, nullptr); }
};

}

void requireDrive(const std::wstring& root, uint32_t serial) {
    NoMessages quiet;
    DWORD now = 0;
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, &now, nullptr, nullptr, nullptr, 0) || now != serial) throw Error("There is another drive, or none, at " + utf8(root) + " now. Choose the drive again.");
}

std::vector<Drive> usbDrives() {
    std::vector<Drive> drives;
    NoMessages quiet;
    for (DWORD all = GetLogicalDrives(), i = 0; i < 26; i++) {
        if (!(all >> i & 1)) continue;
        Drive d{std::wstring(1, (wchar_t)(L'A' + i)) + L":\\"};
        auto type = GetDriveTypeW(d.root.c_str());
        if ((type != DRIVE_REMOVABLE && type != DRIVE_FIXED) || !onUsb(d.root)) continue;
        wchar_t name[MAX_PATH + 1] = L"";
        ULARGE_INTEGER free{}, total{};
        DWORD serial = 0;
        if (!GetVolumeInformationW(d.root.c_str(), name, MAX_PATH + 1, &serial, nullptr, nullptr, nullptr, 0) || !GetDiskFreeSpaceExW(d.root.c_str(), &free, &total, nullptr)) continue;
        d.name = name;
        d.serial = serial;
        d.free = free.QuadPart;
        d.total = total.QuadPart;
        d.fs = fileSystemOf(d.root);
        drives.push_back(d);
    }
    return drives;
}

std::wstring textOf(const Drive& d) {
    const std::wstring fs = d.fs.empty() ? L"" : d.fs + L", ";
    const std::wstring warn = d.fs.starts_with(L"FAT") ? L" - max 4 GB" : L"";
    return d.root.substr(0, 2) + L"  " + (d.name.empty() ? L"USB drive" : d.name) + L" (" + fs + sizeText(d.total) + L", " + sizeText(d.free) + L" free" + warn + L")";
}

}
