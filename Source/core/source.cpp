#include "source.h"
#include "components.h"
#include "folder.h"
#include "startover.h"
#include "wimbuild.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace forge {

namespace {

const std::wstring kNtdll = L"amd64_microsoft-windows-ntdll_";

[[noreturn]] void fail(const char* what, const std::wstring& path, const std::error_code& ec) { throw Error(errorText(what, path, (unsigned long)ec.value())); }

bool exists(const std::wstring& path) { return GetFileAttributesW(longPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

}

void makeDirs(const std::wstring& dir) {
    std::error_code ec;
    if (fs::is_directory(longPath(dir), ec)) return;      // create_directories fails for the top of a drive
    fs::create_directories(longPath(dir), ec);
    if (ec) fail("Cannot create", dir, ec);
}

void removeTree(const std::wstring& dir, bool wait) {
    const auto most = wait ? HeldFolder::retryFor : std::chrono::milliseconds(0);
    if (HeldFolder held(dir, most); held) {
        for (auto& name : held.names()) held.remove(name, nullptr, most);
        return held.remove(most);
    }
    std::error_code ec;                                   // a file, a link or nothing
    fs::remove(longPath(dir), ec);
    if (ec) fail("Cannot delete", dir, ec);
}

void removeTree(const std::wstring& dir, Progress& progress, const wchar_t* point, std::wstring_view last) {
    HeldFolder held(dir, HeldFolder::retryFor);
    if (!held) return removeTree(dir);
    auto names = held.names();
    const bool ends = std::erase(names, last) > 0;
    for (size_t i = 0; i < names.size(); i++) {
        held.remove(names[i]);
        faultPoint(point);
        if (progress.step) progress.step(L"Deleting", i + 1, names.size());
    }
    if (ends) held.remove(std::wstring(last));
    held.remove();
}

std::vector<std::wstring> namesIn(const std::wstring& dir) {
    std::vector<std::wstring> names;
    if (!present(dir)) return names;
    std::error_code ec;
    for (fs::directory_iterator it(longPath(dir), ec), end; !ec && it != end; it.increment(ec)) names.push_back(it->path().filename().wstring());
    if (ec) fail("Cannot read", dir, ec);
    return names;
}

std::wstring rootFromChoice(std::wstring_view chosen) {
    std::wstring p(chosen);
    while (!p.empty() && iswspace(p.back())) p.pop_back();
    p.erase(0, std::find_if_not(p.begin(), p.end(), [](wchar_t c) { return iswspace(c); }) - p.begin());
    std::ranges::replace(p, L'/', L'\\');
    if (p.starts_with(L"\\\\?\\") || p.starts_with(L"\\\\.\\"))     // these skip the checks below
        throw Error("Choose a normal folder path, not one that starts with \\\\?\\ or \\\\.\\.");
    bool drive = p.size() >= 3 && ((p[0] | 32) >= L'a' && (p[0] | 32) <= L'z') && p[1] == L':' && p[2] == L'\\';
    if (!drive && !p.starts_with(L"\\\\"))
        throw Error("Choose a full folder path, such as D:\\RepairSource or \\\\server\\share\\RepairSource.");
    std::wstring full(32768, L'\0');
    DWORD n = GetFullPathNameW(p.c_str(), (DWORD)full.size(), full.data(), nullptr);
    if (!n || n >= full.size()) throw Error(errorText("Not a usable folder:", p, GetLastError()));
    full.resize(n);
    while (full.size() > 3 && full.back() == L'\\') full.pop_back();
    size_t cut = full.rfind(L'\\');
    if (NoCaseEqual()(full.substr(cut + 1), L"WinSxS")) full.resize(cut == 2 ? 3 : cut);   // they chose the WinSxS folder itself
    wchar_t buf[MAX_PATH];
    std::wstring win(buf, GetWindowsDirectoryW(buf, MAX_PATH));
    if (NoCaseEqual()(full, win) || (full.size() > win.size() && full[win.size()] == L'\\' && NoCaseEqual()(full.substr(0, win.size()), win)))
        throw Error("The folder is inside this PC's Windows folder.");
    return full;
}

RepairSource::RepairSource(std::wstring root, Progress& progress) : root_(std::move(root)), history_(root_) {
    makeDirs(root_);
    auto lockPath = longPath(joinPath(root_, L"_running.lock"));
    bool waited = false;
    int denied = 0;
    for (;;) {
        HANDLE h = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { lock_ = h; break; }
        DWORD error = GetLastError();
        // Also the answer while another run deletes its lock file. Still there after 2 seconds: we may not write here
        if (error == ERROR_ACCESS_DENIED && denied++ < 40) {
            progress.check();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (error != ERROR_SHARING_VIOLATION) throw Error(errorText("Cannot create", lockPath, error));   // only "file in use" means another run
        if (!waited && progress.log) progress.log(L"Another run is updating " + root_ + L". Waiting for it to finish, then this one starts by itself (Ctrl+C to cancel).");
        waited = true;
        denied = 0;
        // Short slices so Cancel works at once
        for (auto t = std::chrono::milliseconds(0); t < lockPoll; t += std::chrono::milliseconds(50)) {
            progress.check();
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<long long>(50, lockPoll.count())));
        }
    }
    if (waited && progress.log) progress.log(L"The other run finished. Starting.");
    try {
        dropNewWim(root_);
        try {
            resumed = std::ranges::any_of(std::initializer_list<const wchar_t*>{L"_removed", L"_new\\complete", L"_new\\swapping"}, [&](auto name) { return present(joinPath(root_, name)); });
            undone = recover(root_, progress);
        }
        catch (const std::exception& e) {
            problem = std::string(e.what()) + " Until this is solved, nothing in this repair source can be changed. Every time the folder is opened, it is tried again.";
            if (progress.warn) progress.warn(wide(problem));
        }
        if (problem.empty()) makeDirs(winsxs());          // not before: during a swap there may be none, and an empty one would be in the way
    }
    catch (...) { unlock(); throw; }                      // no destructor runs
}

void RepairSource::requireReady() const {
    if (!problem.empty()) throw Error(problem);
    if (auto fresh = joinPath(root_, L"_new"); present(fresh)) throw Error("Starting over has not finished: " + utf8(fresh) + " is still there. Put the new source in place first, or open this folder again.");
}

RepairSource::~RepairSource() { unlock(); }

void RepairSource::unlock() {
    if (!lock_) return;
    CloseHandle(lock_);
    DeleteFileW(longPath(joinPath(root_, L"_running.lock")).c_str());     // fails if a waiting run has it by now, which is right
}

std::wstring RepairSource::winsxs() const { return joinPath(root_, L"WinSxS"); }
std::wstring RepairSource::staged() const { return joinPath(root_, L"_staging\\Windows\\WinSxS"); }

// Read from the ntdll folders, as the script does; any family counts, so newer Windows works
uint32_t RepairSource::family() const {
    std::error_code ec;
    uint32_t family = 0;
    bool anyComponent = false;
    for (fs::directory_iterator it(longPath(winsxs()), ec), end; !ec && it != end; it.increment(ec)) {
        auto c = parseComponent(it->path().filename().wstring());
        if (!c) continue;
        anyComponent = true;
        uint32_t f = ntdllFamily(*c);
        if (!f) continue;
        if (family && f != family)
            throw UnknownFamily("This folder holds two Windows families (" + std::to_string(family) + " and " + std::to_string(f) + "). One folder holds one family.");
        family = f;
    }
    if (ec) fail("Cannot read", winsxs(), ec);
    if (!family && anyComponent) throw UnknownFamily(utf8(winsxs()) + " does not look like a Windows repair source: it has components but no ntdll." +
                                                  (present(joinPath(root_, L"WinSxS_old")) ? "" : " If a first load was interrupted, move the WinSxS folder somewhere else and start again."));      // else see oldMayBeGood
    return family ? family : expected;
}

FileMap RepairSource::inventory(const Progress* progress) const { return filesUnder(winsxs(), progress); }

FileMap filesUnder(const std::wstring& dir, const Progress* progress) {
    FileMap have;
    auto base = longPath(dir);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        if (progress) progress->check();
        if (!it->is_regular_file(ec)) continue;
        auto size = it->file_size(ec);
        if (!ec) have[it->path().native().substr(base.size() + 1)] = size;
    }
    if (ec) fail("Cannot read", dir, ec);
    return have;
}

void RepairSource::newStaging() {
    removeTree(joinPath(root_, L"_staging"));
    makeDirs(staged());
}

void RepairSource::dropStaging(Progress* progress) {
    try {
        if (progress && progress->step) {                 // of an image it has 100,000 files, which takes a while
            const auto store = HeldFolder(joinPath(root_, L"_staging")).in(L"Windows").in(L"WinSxS");
            const auto names = store.names();
            for (size_t i = 0; i < names.size(); i++) store.remove(names[i]), progress->step(L"Deleting", i + 1, names.size());
        }
        removeTree(joinPath(root_, L"_staging"));
    }
    catch (const Error&) {}
}

MoveResult RepairSource::moveStaged(const FileMap& files, const FileMap& have) {
    MoveResult r;
    std::unordered_map<std::wstring, bool, NoCaseHash, NoCaseEqual> movedDirs;
    bool begun = false;
    auto move = [&](const std::wstring& from, const std::wstring& to, DWORD flags) {
        if (!begun && beforeMove) beforeMove(have);
        // Windows does not move a folder while a virus scanner reads a file in it, and hours of work hang on this
        if (DWORD error = moveFile(from, to, flags, (int)moveFor.count())) {
            if (!isInUse(error)) throw Error(errorText("Cannot move in", to, error));
            const auto who = usedBy({from, to});
            throw InTheWay(errorText("Cannot move in", to, error) + ". " + (who.empty() ? "Another program, such as a virus scanner, may have a file in it open" : "A file in it is open in " + utf8(who)) + ". It was tried again for a minute");
        }
        if (!std::exchange(begun, true)) unlisted++;
    };
    // ntdll goes first, because it tells the family: a first load that stops halfway can then be run again, and only with the same family
    std::vector<const FileMap::value_type*> ordered;
    for (auto& f : files) ordered.push_back(&f);
    std::ranges::partition(ordered, [](auto* f) { return NoCaseEqual()(f->first.substr(0, kNtdll.size()), kNtdll); });
    for (auto* f : ordered) {
        auto& [k, size] = *f;
        auto from = joinPath(staged(), k), to = joinPath(winsxs(), k);
        std::wstring top = k.substr(0, k.find(L'\\'));
        if (movedDirs.contains(top)) { r.added++; r.bytes += size; continue; }
        if (!exists(from)) throw Error("The checked file is missing from staging: " + utf8(from));
        if (have.contains(k)) {
            if (isCompressed(from)) continue;
            move(from, to, MOVEFILE_REPLACE_EXISTING);
            r.replaced++;
        }
        else {
            if (top.size() != k.size() && !exists(joinPath(winsxs(), top))) {
                // New component: one rename instead of a move per file
                move(joinPath(staged(), top), joinPath(winsxs(), top), 0);
                movedDirs[top] = true;
                faultPoint(L"moving");
            }
            else { makeDirs(to.substr(0, to.rfind(L'\\'))); move(from, to, 0); }
            r.added++;
        }
        r.bytes += size;
    }
    dropStaging();
    return r;
}

}
