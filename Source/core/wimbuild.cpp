#include "wimbuild.h"
#include "copyfile.h"
#include "wim.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace forge {

namespace {

const std::wstring kInside = L"\\Windows\\WinSxS", kTaken = L"Taken: ", kMark = L"Source: ";        // DISM looks for the folder at this place

std::wstring tempPath(const std::wstring& root) { return repairWimPath(root) + L".tmp"; }

struct Handle { HANDLE h; ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); } };

HANDLE openToLook(const std::wstring& path) {
    HANDLE h = CreateFileW(longPath(path).c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot read", path, GetLastError()));
    return h;
}

// changed: when anything of the file was last written, by the clock of its disk. Unpacking and copying always renew it, while written keeps the old date from the image
struct Item { std::wstring name; bool folder; uint64_t size; int64_t written, changed; };

// All that is in the folder, each folder just before what is in it. A link to a folder is one thing: what is behind it does not belong here
void lookInto(const std::wstring& dir, const std::wstring& prefix, std::vector<uint64_t>& buffer, std::vector<Item>& items, Progress& progress) {
    progress.check();
    std::vector<Item> here;
    std::vector<std::wstring> inside;
    {
        Handle d{openToLook(dir)};
        while (GetFileInformationByHandleEx(d.h, FileFullDirectoryInfo, buffer.data(), (DWORD)(buffer.size() * sizeof buffer[0])))
            for (auto at = (const char*)buffer.data();;) {
                auto& e = *(const FILE_FULL_DIR_INFO*)at;
                std::wstring name(e.FileName, e.FileNameLength / 2);
                bool folder = e.FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
                if (name != L"." && name != L"..") {
                    inside.push_back(folder && !(e.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? name : L"");
                    here.push_back({prefix + name, folder, folder ? 0 : (uint64_t)e.EndOfFile.QuadPart, e.LastWriteTime.QuadPart, e.ChangeTime.QuadPart});
                }
                if (!e.NextEntryOffset) break;
                at += e.NextEntryOffset;
            }
        if (DWORD error = GetLastError(); error != ERROR_NO_MORE_FILES) throw Error(errorText("Cannot read", dir, error));
    }
    for (size_t i = 0; i < here.size(); i++) {
        items.push_back(std::move(here[i]));
        if (!inside[i].empty()) lookInto(joinPath(dir, inside[i]), prefix + inside[i] + L"\\", buffer, items, progress);
    }
}

std::vector<Item> itemsOf(const std::wstring& dir, Progress& progress) {
    std::vector<Item> items;
    std::vector<uint64_t> buffer(8192);                   // one for all, and not on the stack: folders can be deep
    lookInto(dir, L"", buffer, items, progress);
    return items;
}

// What the source is now: builds.csv, and the name and size of each file. builds.csv alone does not tell of a clean-up that kept all rows, or of a load that was stopped
std::wstring stampOf(const std::wstring& root, const std::vector<Item>& items) {
    auto csv = joinPath(root, L"builds.csv");
    auto data = present(csv) ? readFile(csv) : std::vector<uint8_t>{};
    std::vector<const Item*> files;
    for (auto& i : items) if (!i.folder) files.push_back(&i);
    std::ranges::sort(files, {}, [](auto* i) -> auto& { return i->name; });
    for (auto* i : files) {
        auto line = "\n" + utf8(i->name) + "|" + std::to_string(i->size);
        data.insert(data.end(), line.begin(), line.end());
    }
    return wide(sha256(data));
}

// Which folder it is, also after it was renamed: another one can hold other data under the same names, sizes and dates. "" if the disk cannot tell
std::wstring folderId(const std::wstring& dir) {
    Handle d{openToLook(dir)};
    wchar_t system[MAX_PATH + 1] = L"";
    BY_HANDLE_FILE_INFORMATION i{};
    // NTFS keeps the time of the last change, too. The IDs of ReFS are longer than this call can tell
    if (!GetVolumeInformationByHandleW(d.h, nullptr, 0, nullptr, nullptr, nullptr, system, MAX_PATH) || _wcsicmp(system, L"NTFS") || !GetFileInformationByHandle(d.h, &i)) return L"";
    wchar_t text[40];
    swprintf(text, std::size(text), L"%08lx%08lx%08lx", i.dwVolumeSerialNumber, i.nFileIndexHigh, i.nFileIndexLow);
    return text;
}

// The time now by the clock of the disk of the folder, which can be another PC
int64_t diskTime(const std::wstring& root) {
    auto file = tempPath(root);
    FILE_BASIC_INFO i{};
    bool ok;
    try {
        writeFile(file, std::vector<uint8_t>{0});
        Handle h{openToLook(file)};
        ok = GetFileInformationByHandleEx(h.h, FileBasicInfo, &i, sizeof i);
    }
    catch (...) { dropNewWim(root); throw; }
    dropNewWim(root);
    if (!ok) throw Error("Cannot read the time of " + utf8(file));
    return i.ChangeTime.QuadPart ? i.ChangeTime.QuadPart : i.LastWriteTime.QuadPart;
}

struct Taken { std::wstring folder; int64_t time = 0; };   // from which folder a WIM was made, and when that began

// The description of image 1: "Builds: ... . Taken: <folder id> <time>. Source: <stamp>"
Taken takenOf(const std::wstring& description) {
    Taken t;
    auto at = description.rfind(kTaken);
    if (at == description.npos) return t;
    auto text = description.substr(at + kTaken.size());
    auto space = text.find(L' ');
    if (space == text.npos) return t;
    t.folder = text.substr(0, space);
    t.time = _wcstoi64(text.c_str() + space, nullptr, 10);
    return t;
}

void requireOurs(const std::wstring& root) {
    auto file = repairWimPath(root);
    if (!present(file)) return;
    try {
        Progress none;
        if (Wim(file, none).name(1) == kRepairImage) return;
    }
    catch (const Error&) {}
    throw Error(utf8(file) + " was not made by this program, or it cannot be read now, so it is not replaced. Move it somewhere else first.");
}

std::wstring madeAt(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    SYSTEMTIME utc{}, t{};
    if (!GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a) || !FileTimeToSystemTime(&a.ftLastWriteTime, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t)) return L"";
    wchar_t text[32];
    swprintf(text, std::size(text), L"%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    return text;
}

// The virus scanner checks each file when it is opened for the first time, and libwim opens one after the other: 34 files a second.
// Opened by eight threads first, it is 400, and libwim does not wait any more
void openAll(const std::wstring& dir, const std::vector<std::wstring>& names, Progress& progress) {
    const auto base = longPath(dir) + L"\\";
    std::atomic<size_t> next{0}, done{0};
    std::atomic<bool> stop{false};
    {
        struct Stop { std::atomic<bool>& stop; ~Stop() { stop = true; } };
        std::vector<std::jthread> threads;
        Stop atEnd{stop};                                 // also if something is thrown; before the threads are waited for
        for (int t = 0; t < 8; t++) threads.emplace_back([&] {
            for (size_t i; !stop && (i = next++) < names.size(); done++) try {
                HANDLE h = CreateFileW((base + names[i]).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (h == INVALID_HANDLE_VALUE) continue;  // libwim says it
                char byte; DWORD n;
                (void)ReadFile(h, &byte, 1, &n, nullptr);
                CloseHandle(h);
            }
            catch (const std::exception&) {}              // no memory for the path: libwim opens this one then
        });
        for (;;) {
            size_t now = done;
            if (progress.step) progress.step(L"Opening files", now, names.size());
            progress.check();
            if (now >= names.size()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}

// What a WIM of the source needs to hold the same as WinSxS now. Paths are relative
struct Changes {
    std::vector<std::wstring> gone, added;                // added: also what has changed. A new folder stands for all that is in it
    std::vector<std::wstring> files; uint64_t bytes = 0;  // the files of added, and their size
};

// reuse: also what is there under the same name and size counts as changed, if it was written since that WIM was made
Changes changesOf(const Wim& wim, const std::vector<Item>& items, const Taken* reuse = nullptr) {
    std::unordered_map<std::wstring, WimEntry, NoCaseHash, NoCaseEqual> held;
    for (auto& e : wim.list(1, kInside)) held.emplace(e.path.substr(kInside.size() + 1), e);
    Changes c;
    std::wstring inNew;                                   // the new folder that these are in, with a backslash
    for (auto& i : items) {
        auto old = held.find(i.name);
        bool there = old != held.end() && old->second.directory == i.folder;
        bool same = there && (i.folder || (old->second.size == i.size && (!reuse || (old->second.written == i.written && i.changed && i.changed < reuse->time))));
        if (there) held.erase(old);                       // else it stays in held, and so goes first
        if (same) continue;
        if (!i.folder) c.files.push_back(i.name), c.bytes += i.size;
        if (!inNew.empty() && i.name.starts_with(inNew)) continue;
        c.added.push_back(i.name);
        if (i.folder) inNew = i.name + L"\\";
    }
    for (auto& h : held) c.gone.push_back(h.first);
    return c;
}

// The checks that each new one has to pass. file: the name it will get, instead of temp
void check(const std::wstring& temp, const std::wstring& file, const std::wstring& winsxs, Progress& progress) {
    faultPoint(L"wim-written");
    Wim wim(temp, progress);                              // closed before it is renamed or deleted
    wim.verify();
    auto c = changesOf(wim, itemsOf(winsxs, progress));
    if (!c.added.empty() || !c.gone.empty())
        throw Error(utf8(fs::path(file).filename().wstring()) + " was not made, because it would not hold the same as WinSxS: " + utf8(!c.files.empty() ? c.files[0] : !c.added.empty() ? c.added[0] : c.gone[0]) + ". Did something else change this folder meanwhile? Try again.");
    progress.check();
    faultPoint(L"wim-verified");
}

void update(const RepairSource& source, const std::vector<Item>& items, uint64_t bytes, const std::wstring& description, Progress& progress) {
    auto& root = source.root();
    auto file = repairWimPath(root);
    {
        Wim old(file, progress);
        auto taken = takenOf(old.description(1));
        if (taken.folder.empty() || taken.folder != folderId(source.winsxs())) throw Error("the old one was made from another WinSxS folder, or the disk cannot tell what has changed since");
        auto c = changesOf(old, items, &taken);
        requireSpace(root, wimUpdateSpaceFor(fs::file_size(longPath(file)), c.bytes, bytes));
        if (progress.log) progress.log(L"Updating " + file + L": " + std::to_wstring(c.files.size()) + L" new or changed files, " + gbText(c.bytes) + L" GB; " + std::to_wstring(c.gone.size()) + L" files and folders to take out");
        openAll(source.winsxs(), c.files, progress);
        std::vector<std::pair<std::wstring, std::wstring>> added;
        for (auto& a : c.added) added.emplace_back(joinPath(source.winsxs(), a), kInside + L"\\" + a);
        for (auto& g : c.gone) g = kInside + L"\\" + g;
        old.writeChanged(tempPath(root), 1, c.gone, added, description);
    }
    check(tempPath(root), repairWimPath(root), source.winsxs(), progress);
}

void requireSource(const RepairSource& source) {
    auto& root = source.root();
    source.requireReady();
    if (present(joinPath(root, L"_removed"))) throw Error("An earlier clean-up of " + utf8(root) + " has not finished. Open this folder again to finish it.");
    if (!source.family()) throw Error("There is no repair source in " + utf8(root) + " yet.");
}

std::wstring buildsText(RepairSource& source) {
    std::wstring builds;
    for (auto& r : source.history().rows()) builds += (builds.empty() ? L"" : L", ") + r.build;
    return L"Builds: " + builds;
}

}

std::wstring repairWimPath(const std::wstring& root) { return joinPath(root, L"WinSxS.wim"); }

RepairWim repairWimOf(const std::wstring& root) {
    RepairWim w;
    try {
        auto file = repairWimPath(root);
        if (!present(file)) return w;
        w = {WimState::Unknown, madeAt(file)};
        Progress none;
        Wim wim(file, none);
        if (wim.name(1) != kRepairImage) return w;
        w.state = WimState::Old;
        auto text = wim.description(1);
        if (auto at = text.rfind(kMark); at != text.npos) {
            auto winsxs = joinPath(root, L"WinSxS");
            auto items = itemsOf(winsxs, none);
            auto taken = takenOf(text);
            if (text.substr(at + kMark.size()) == stampOf(root, items) && taken.folder == folderId(winsxs) && std::ranges::none_of(items, [&](auto& i) { return !i.folder && i.changed >= taken.time; })) w.state = WimState::UpToDate;
        }
    }
    catch (const std::exception&) {}                      // what is known by then
    return w;
}

namespace {

// It was long work, so if the old one is in use for longer, the new one gets a free name beside it
std::wstring putInPlace(const std::wstring& temp, const std::wstring& file, bool replace) {
    DWORD error = 0;
    for (int i = 0; i < 5; i++) {                         // each tries for two seconds
        error = moveFile(temp, file, MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0));
        if (!error) return file;
        if (!isInUse(error)) break;
    }
    const auto stem = file.substr(0, file.rfind(L'.'));
    for (int n = 2; n < 100; n++) {
        const auto other = stem + L" (" + std::to_wstring(n) + L")" + file.substr(stem.size());
        const DWORD failed = moveFile(temp, other, MOVEFILE_WRITE_THROUGH);
        if (!failed) return other;
        if (failed != ERROR_ALREADY_EXISTS && failed != ERROR_FILE_EXISTS) break;
    }
    throw Error(errorText("Cannot put in place", file, error));
}

}

uint64_t wimSpaceFor(uint64_t sourceBytes) { return sourceBytes / 100 * 60 + (100 << 20); }    // measured: 46 % of a source of 13 GB, 41 % of one of 24 GB

uint64_t wimUpdateSpaceFor(uint64_t oldWim, uint64_t newFiles, uint64_t sourceBytes) { return std::min(oldWim + wimSpaceFor(newFiles), wimSpaceFor(sourceBytes)); }

void dropNewWim(const std::wstring& root) { DeleteFileW(longPath(tempPath(root)).c_str()); }

WimWay buildRepairWim(RepairSource& source, Progress& progress, WimWay way) {
    auto& root = source.root();
    requireSource(source);
    requireOurs(root);
    dropNewWim(root);
    auto say = [&](const std::wstring& text) { if (progress.log) progress.log(text); };
    std::vector<Item> items;
    std::vector<std::wstring> names;
    std::wstring description;
    uint64_t bytes = 0;
    auto look = [&] {
        // Before the look: what is written from here on counts as changed. What was written until now does not, so not in the same tick of the clock
        const auto first = diskTime(root);
        auto now = first;
        for (int i = 0; now == first && i < 3000; i++) { Sleep(1); now = diskTime(root); }
        items = itemsOf(source.winsxs(), progress);
        names.clear();
        bytes = 0;
        for (auto& i : items) if (!i.folder) names.push_back(i.name), bytes += i.size;
        description = buildsText(source) + L". " + kTaken + folderId(source.winsxs()) + L" " + std::to_wstring(now) + L". " + kMark + stampOf(root, items);
    };
    look();

    if (way == WimWay::Update && !present(repairWimPath(root))) say(L"There is no WinSxS.wim to update, so it is made completely.");
    else if (way == WimWay::Update) try {
        update(source, items, bytes, description, progress);
        return way;
    }
    catch (const Error& e) {
        dropNewWim(root);
        say(L"Updating WinSxS.wim did not work, so it is made completely: " + wide(e.what()));
        look();                                           // that was some time ago
    }
    catch (...) { dropNewWim(root); throw; }

    requireSpace(root, wimSpaceFor(bytes));
    say(L"Making " + repairWimPath(root) + L" from " + std::to_wstring(names.size()) + L" files, " + gbText(bytes) + L" GB");
    try {
        openAll(source.winsxs(), names, progress);
        captureWim(tempPath(root), source.winsxs(), kInside, kRepairImage, description, progress);
        check(tempPath(root), repairWimPath(root), source.winsxs(), progress);
    }
    catch (...) { dropNewWim(root); throw; }
    return WimWay::Full;
}

void requireTarget(const std::wstring& file, uint64_t bytes) {
    requireReplaceable(file);
    const auto dir = file.substr(0, file.rfind(L'\\') + 1), temp = file + kPart;
    makeDirs(dir);
    // What a crash left, of any name: several GB each. One that is being written cannot be deleted
    WIN32_FIND_DATAW found;
    if (HANDLE f = FindFirstFileW(longPath(dir + L"*.wim" + kPart).c_str(), &found); f != INVALID_HANDLE_VALUE) {
        do if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(longPath(dir + found.cFileName).c_str()); while (FindNextFileW(f, &found));
        FindClose(f);
    }
    HANDLE h = CreateFileW(longPath(temp).c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot write to", dir, GetLastError()));
    CloseHandle(h);
    // 41 to 46 % were measured, so at 35 % it is sure that it will not fit on FAT32
    if (auto why = copyProblem(fileSystemOf(dir), bytes / 100 * 35, UINT64_MAX); !why.empty()) throw Error(why);
    requireSpace(dir, wimSpaceFor(bytes));
}

std::wstring buildWimTo(RepairSource& source, const std::wstring& file, Progress& progress, bool replace, const std::wstring& description) {
    requireSource(source);
    const auto temp = file + kPart;
    std::vector<std::wstring> names;
    uint64_t bytes = 0;
    for (auto& i : itemsOf(source.winsxs(), progress)) if (!i.folder) names.push_back(i.name), bytes += i.size;
    requireTarget(file, bytes);
    if (progress.log) progress.log(L"Making " + file + L" from " + std::to_wstring(names.size()) + L" files, " + gbText(bytes) + L" GB");
    try {
        openAll(source.winsxs(), names, progress);
        captureWim(temp, source.winsxs(), kInside, kRepairImage, description.empty() ? buildsText(source) : description, progress);
        check(temp, file, source.winsxs(), progress);
        progress.check();
        return putInPlace(temp, file, replace);
    }
    catch (...) { DeleteFileW(longPath(temp).c_str()); throw; }
}

bool placeRepairWim(const RepairSource& source) {
    requireOurs(source.root());                           // again: one may have been put there meanwhile
    auto to = repairWimPath(source.root());
    if (DWORD error = moveFile(tempPath(source.root()), to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (isInUse(error)) return false;
        throw Error(errorText("Cannot put in place", to, error));
    }
    faultPoint(L"wim-renamed");
    return true;
}

}
