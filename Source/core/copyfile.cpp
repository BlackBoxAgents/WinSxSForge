#include "copyfile.h"
#include "source.h"
#include <windows.h>
#include <aclapi.h>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>

namespace forge {

namespace {

struct Closer { void operator()(HANDLE h) const { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); } };
using File = std::unique_ptr<void, Closer>;
struct Unmap { void operator()(void* p) const { VirtualFree(p, 0, MEM_RELEASE); } };
using Buffer = std::unique_ptr<void, Unmap>;              // aligned to a page, as reading past the cache needs it

constexpr DWORD kChunk = 4 << 20;

File open(const std::wstring& path, DWORD access, DWORD flags) {
    File f(CreateFileW(longPath(path).c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, flags, nullptr));
    if (f.get() == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot open", path, GetLastError()));
    return f;
}

uint64_t sizeOf(const File& f, const std::wstring& path) {
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f.get(), &size)) throw Error(errorText("Cannot read", path, GetLastError()));
    return (uint64_t)size.QuadPart;
}

struct Running { Progress& progress; std::exception_ptr thrown; };
DWORD CALLBACK onCopy(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, void* context) {
    auto& [progress, thrown] = *static_cast<Running*>(context);
    try {
        progress.check();
        if (progress.step) progress.step(L"Copying", (uint64_t)done.QuadPart, (uint64_t)total.QuadPart);
    }
    catch (...) { thrown = std::current_exception(); return PROGRESS_CANCEL; }           // must not go through Windows' code
    return PROGRESS_CONTINUE;
}

void compare(const std::wstring& original, const std::wstring& copy, Progress& progress) {
    // The copy is read from the disk itself, not from the memory of this PC
    auto a = open(original, GENERIC_READ, FILE_FLAG_SEQUENTIAL_SCAN), b = open(copy, GENERIC_READ, FILE_FLAG_NO_BUFFERING);
    auto size = sizeOf(a, original);
    auto different = [&] { return Error("The copy of " + utf8(original) + " is not the same as the original, so it was thrown away. The drive or the connection may be faulty. Try again."); };
    if (sizeOf(b, copy) != size) throw different();
    Buffer x(VirtualAlloc(nullptr, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)), y(VirtualAlloc(nullptr, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!x || !y) throw Error("There is not enough memory to compare the copy.");
    for (uint64_t done = 0; done < size;) {
        progress.check();
        DWORD n = 0, m = 0;
        if (!ReadFile(a.get(), x.get(), kChunk, &n, nullptr)) throw Error(errorText("Cannot read", original, GetLastError()));
        if (!ReadFile(b.get(), y.get(), kChunk, &m, nullptr)) throw Error(errorText("Cannot read", copy, GetLastError()));
        if (!n || n != m || memcmp(x.get(), y.get(), n)) throw different();
        done += n;
        if (progress.step) progress.step(L"Comparing", done, size);
    }
}

}

std::wstring fileSystemOf(const std::wstring& dir) {
    wchar_t name[MAX_PATH + 1] = L"";
    return GetVolumeInformationW(joinPath(volumeOf(dir), L"").c_str(), nullptr, 0, nullptr, nullptr, nullptr, name, MAX_PATH) ? name : L"";
}

std::wstring whoMayChange(const std::wstring& dir, bool includeUsers) {
    const bool share = includeUsers || dir.starts_with(L"\\\\") || GetDriveTypeW(joinPath(volumeOf(dir), L"").c_str()) == DRIVE_REMOTE;
    auto at = dir;
    for (size_t cut; GetFileAttributesW(longPath(at).c_str()) == INVALID_FILE_ATTRIBUTES; at.resize(cut == 2 ? 3 : cut)) if ((cut = at.rfind(L'\\')) == at.npos || cut < 2 || at.size() <= 3) return L"";
    DWORD flags = 0;
    if (!GetVolumeInformationW(joinPath(volumeOf(at), L"").c_str(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) || !(flags & FILE_PERSISTENT_ACLS)) return L"";
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR all = nullptr;
    if (GetNamedSecurityInfoW(longPath(at).c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &all)) return L"";
    std::unique_ptr<void, decltype(&LocalFree)> kept(all, LocalFree);
    if (!acl) return L"Everyone";                         // no list at all: all is allowed

    constexpr DWORD kChange = FILE_WRITE_DATA | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;
    // For the folder itself, or for the files that are made in it. The first entry that names a right decides it
    auto may = [&](WELL_KNOWN_SID_TYPE type, bool files) {
        BYTE sid[SECURITY_MAX_SID_SIZE];
        DWORD size = sizeof sid, allowed = 0, denied = 0;
        if (!CreateWellKnownSid(type, nullptr, sid, &size)) return false;
        for (DWORD i = 0; i < acl->AceCount; i++) {
            void* p = nullptr;
            if (!GetAce(acl, i, &p)) continue;
            auto& ace = *(const ACCESS_ALLOWED_ACE*)p;    // the one that denies looks the same
            if (ace.Header.AceType != ACCESS_ALLOWED_ACE_TYPE && ace.Header.AceType != ACCESS_DENIED_ACE_TYPE) continue;
            if (files ? !(ace.Header.AceFlags & OBJECT_INHERIT_ACE) : (ace.Header.AceFlags & INHERIT_ONLY_ACE) != 0) continue;
            if (!EqualSid((PSID)&ace.SidStart, sid)) continue;
            DWORD mask = ace.Mask;
            GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            MapGenericMask(&mask, &map);
            if (ace.Header.AceType == ACCESS_ALLOWED_ACE_TYPE) allowed |= mask & ~denied;
            else denied |= mask & ~allowed;
        }
        return (allowed & kChange) != 0;
    };
    std::vector<std::wstring> who;
    for (auto& [type, name] : {std::pair{WinWorldSid, L"Everyone"}, {WinBuiltinGuestsSid, L"Guests"}, {WinAnonymousSid, L"Anonymous"}}) if (may(type, false) || may(type, true)) who.push_back(name);
    if (share) for (auto& [type, name] : {std::pair{WinAuthenticatedUserSid, L"Authenticated Users"}, {WinBuiltinUsersSid, L"Users"}}) if (may(type, false) || may(type, true)) who.push_back(name);
    std::wstring text;
    for (size_t i = 0; i < who.size(); i++) text += (!i ? L"" : i + 1 == who.size() ? L" and " : L", ") + who[i];
    return text;
}

std::string copyProblem(const std::wstring& fileSystem, uint64_t bytes, uint64_t free) {
    if (fileSystem.starts_with(L"FAT") && bytes > UINT32_MAX)
        return "This drive has the file system " + utf8(fileSystem) + ", which cannot hold a file of 4 GB or more. Format it as NTFS or exFAT, or choose another one.";
    if (bytes <= free) return "";
    char text[96];
    snprintf(text, sizeof text, "There is not enough space: %.1f GB needed, %.1f GB free.", bytes / 1073741824.0, free / 1073741824.0);
    return text;
}

void dropLeftWims(const std::wstring& dir) {
    for (auto kind : {L"*.wim", L"*.txt"}) {              // and the list of patches beside it
        WIN32_FIND_DATAW found;
        HANDLE f = FindFirstFileW(longPath(joinPath(dir, std::wstring(kind) + kPart)).c_str(), &found);
        if (f == INVALID_HANDLE_VALUE) continue;
        do if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(longPath(joinPath(dir, found.cFileName)).c_str()); while (FindNextFileW(f, &found));
        FindClose(f);
    }
}

std::wstring copyChecked(const std::wstring& file, const std::wstring& dir, Progress& progress, bool replace, const std::function<void()>& still) {
    progress.check();
    auto target = joinPath(dir, file.substr(file.rfind(L'\\') + 1)), temp = target + kPart;
    auto size = sizeOf(open(file, GENERIC_READ, 0), file);
    if (still) still();                                   // no folder is made on another drive either
    makeDirs(dir);
    std::error_code ec;
    if (std::filesystem::equivalent(longPath(file), longPath(target), ec)) throw Error(utf8(file) + " is already in this folder.");
    requireReplaceable(target);
    if (still) still();
    ULARGE_INTEGER free;
    if (!GetDiskFreeSpaceExW(joinPath(longPath(dir), L"").c_str(), &free, nullptr, nullptr)) throw Error(errorText("Cannot read the free space of", dir, GetLastError()));
    if (auto why = copyProblem(fileSystemOf(dir), size, free.QuadPart); !why.empty()) throw Error(why);
    try {
        Running running{progress, nullptr};
        // Past the cache: it is made for files of this size, and the comparison then reads what is on the disk
        BOOL done = CopyFileExW(longPath(file).c_str(), longPath(temp).c_str(), onCopy, &running, nullptr, COPY_FILE_NO_BUFFERING);
        DWORD error = GetLastError();
        if (running.thrown) std::rethrow_exception(running.thrown);
        if (!done) {
            auto full = diskFullText(dir, error);
            throw Error(full.empty() ? errorText("Cannot copy to", target, error) : full);
        }
        SetFileAttributesW(longPath(temp).c_str(), FILE_ATTRIBUTE_NORMAL);     // a read-only one could not be replaced next time
        if (!FlushFileBuffers(open(temp, GENERIC_READ | GENERIC_WRITE, 0).get())) throw Error(errorText("Cannot write", temp, GetLastError()));
        faultPoint(L"copied");
        compare(file, temp, progress);
        progress.check();
        if (still) still();
        if (DWORD failed = moveFile(temp, target, MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
            throw Error(failed == ERROR_ALREADY_EXISTS ? "Meanwhile there is a file of this name, so nothing was replaced: " + utf8(target) : errorText("Cannot put in place", target, failed));
    }
    catch (...) {
        if (still) still();                               // then that is the reason, and the file there is not ours
        DeleteFileW(longPath(temp).c_str());
        throw;
    }
    return target;
}

}
