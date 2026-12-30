#include "folder.h"
#include "delta.h"
#include "source.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <winternl.h>
#include <atomic>
#include <mutex>
#include <thread>

#pragma comment(lib, "ntdll")

namespace forge {

bool posixDelete = true;

namespace {

constexpr DWORD kLook = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, kAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

struct Entry { std::wstring name; bool folder; };         // folder: a real one, no link

bool gone(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

// By its name in the open folder. 0 or the Windows error
DWORD openIn(HANDLE parent, const std::wstring& name, DWORD access, KeptHandle& handle) {
    UNICODE_STRING text{(USHORT)(name.size() * 2), (USHORT)(name.size() * 2), const_cast<wchar_t*>(name.c_str())};
    OBJECT_ATTRIBUTES at;
    InitializeObjectAttributes(&at, &text, OBJ_CASE_INSENSITIVE, parent, nullptr);
    IO_STATUS_BLOCK io{};
    HANDLE h = nullptr;
    const auto status = NtCreateFile(&h, access | SYNCHRONIZE, &at, &io, nullptr, 0, kAll, FILE_OPEN, FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (status < 0) return RtlNtStatusToDosError(status);
    handle.reset(h);
    return 0;
}

bool isFolder(HANDLE h) {
    FILE_ATTRIBUTE_TAG_INFO i{};
    return GetFileInformationByHandleEx(h, FileAttributeTagInfo, &i, sizeof i) && (i.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(i.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

DWORD list(HANDLE h, std::vector<Entry>& entries) {
    std::vector<uint64_t> buffer(8192);
    while (GetFileInformationByHandleEx(h, FileFullDirectoryInfo, buffer.data(), (DWORD)(buffer.size() * sizeof buffer[0])))
        for (auto at = (const char*)buffer.data();;) {
            auto& e = *(const FILE_FULL_DIR_INFO*)at;
            std::wstring name(e.FileName, e.FileNameLength / 2);
            if (name != L"." && name != L"..") entries.push_back({std::move(name), (e.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(e.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)});
            if (!e.NextEntryOffset) break;
            at += e.NextEntryOffset;
        }
    const auto error = GetLastError();
    return error == ERROR_NO_MORE_FILES ? 0 : error;
}

DWORD removeOpen(HANDLE h) {
    FILE_DISPOSITION_INFO_EX now{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
    if (posixDelete && SetFileInformationByHandle(h, FileDispositionInfoEx, &now, sizeof now)) return 0;
    const auto error = posixDelete ? GetLastError() : ERROR_NOT_SUPPORTED;
    if (error != ERROR_INVALID_PARAMETER && error != ERROR_INVALID_FUNCTION && error != ERROR_NOT_SUPPORTED) return error;
    // FAT, exFAT and some servers do not know that
    FILE_BASIC_INFO plain{};
    plain.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    KeptHandle write;
    if (!openIn(h, L"", FILE_WRITE_ATTRIBUTES, write)) SetFileInformationByHandle(write.get(), FileBasicInfo, &plain, sizeof plain);
    FILE_DISPOSITION_INFO old{TRUE};
    return SetFileInformationByHandle(h, FileDispositionInfo, &old, sizeof old) ? 0 : GetLastError();
}

// at: the path of the parent, for the message
DWORD removeIn(HANDLE parent, const Entry& entry, std::wstring& at) {
    KeptHandle h;
    if (auto error = openIn(parent, entry.name, DELETE | FILE_READ_ATTRIBUTES | (entry.folder ? FILE_LIST_DIRECTORY : 0), h)) return gone(error) ? 0 : (at = joinPath(at, entry.name), error);
    if (entry.folder && isFolder(h.get())) {
        std::vector<Entry> inside;
        auto path = joinPath(at, entry.name);
        auto error = list(h.get(), inside);
        for (size_t i = 0; !error && i < inside.size(); i++) error = removeIn(h.get(), inside[i], path);
        if (error) return at = std::move(path), error;
    }
    const auto error = removeOpen(h.get());
    return error ? (at = joinPath(at, entry.name), error) : 0;
}

// remove: tries it once, returns 0 or the Windows error, and changes at to what could not be deleted
template <class F> void insist(const std::wstring& path, const Progress* progress, std::chrono::milliseconds most, F remove) {
    using Clock = std::chrono::steady_clock;
    std::wstring last;
    for (Clock::time_point until;; std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
        auto at = path;
        const auto error = remove(at);
        if (!error) return;
        if (at != last) last = at, until = Clock::now() + most;                // what was in the way before is gone
        // Another program, such as a virus scanner, has it open, or a deleted name stays until that is closed
        const bool passes = error == ERROR_DIR_NOT_EMPTY || error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_DELETE_PENDING;
        if (!passes || Clock::now() >= until) {
            const auto who = passes && most.count() ? usedBy({at}) : L"";
            throw Error(errorText("Cannot delete", at, error) + (who.empty() ? "" : ". It is open in " + utf8(who)));
        }
        if (progress) progress->check();
    }
}

std::wstring finalPath(HANDLE h, const std::wstring& path, DWORD form) {
    std::wstring real(32768, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(h, real.data(), (DWORD)real.size(), form);
    if (!n || n >= real.size()) throw Error(errorText("Cannot read", path, GetLastError()));
    real.resize(n);
    return real;
}

}

void CloseHandleOf::operator()(void* h) const { CloseHandle(h); }

std::vector<uint8_t> thisUser() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    KeptHandle kept(token);
    alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof user;
    if (!GetTokenInformation(token, TokenUser, user, size, &size)) return {};
    const auto sid = ((TOKEN_USER*)user)->User.Sid;
    return {(BYTE*)sid, (BYTE*)sid + GetLengthSid(sid)};
}

HeldFolder::HeldFolder(const std::wstring& path, std::chrono::milliseconds most, const Progress* progress) : path_(path) {
    insist(path, progress, most, [&](std::wstring&) -> DWORD {
        HANDLE h = CreateFileW(longPath(path).c_str(), kLook | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return gone(GetLastError()) ? 0 : GetLastError();
        handle_.reset(h);
        return 0;
    });
    if (handle_ && !isFolder(handle_.get())) handle_.reset();
}

HeldFolder HeldFolder::in(const std::wstring& name) const {
    KeptHandle h;
    if (handle_ && (openIn(handle_.get(), name, kLook, h) || !isFolder(h.get()))) h.reset();
    return {std::move(h), joinPath(path_, name)};
}

std::vector<std::wstring> HeldFolder::names() const {
    std::vector<Entry> entries;
    if (handle_) if (auto error = list(handle_.get(), entries)) throw Error(errorText("Cannot read", path_, error));
    std::vector<std::wstring> names;
    for (auto& e : entries) names.push_back(std::move(e.name));
    return names;
}

void HeldFolder::remove(const std::wstring& name, const Progress* progress, std::chrono::milliseconds most) const {
    insist(path_, progress, most, [&](std::wstring& at) {
        KeptHandle h;                                     // what it is, tells the handle
        if (openIn(handle_.get(), name, FILE_READ_ATTRIBUTES, h)) h.reset();
        const bool folder = h && isFolder(h.get());
        h.reset();
        return removeIn(handle_.get(), {name, folder}, at);
    });
}

void HeldFolder::remove(std::chrono::milliseconds most) {
    insist(path_, nullptr, most, [&](std::wstring& at) {
        auto error = removeOpen(handle_.get());
        std::vector<Entry> left;
        if (error != ERROR_DIR_NOT_EMPTY || list(handle_.get(), left)) return error;
        for (auto& e : left) if (auto why = removeIn(handle_.get(), e, at)) return why;
        return removeOpen(handle_.get());
    });
    handle_.reset();
}

std::wstring HeldFolder::realPath() const {
    return finalPath(handle_.get(), path_, VOLUME_NAME_DOS);
}

// ---------------------------------------------------------------- Rights

namespace {

struct FreeLocal { void operator()(void* p) const { LocalFree(p); } };
struct FreePrivate { void operator()(void* p) const { DestroyPrivateObjectSecurity(&p); } };
using Security = std::unique_ptr<void, FreeLocal>;

constexpr DWORD kChangeRights = READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES;

bool isTrusted(PSID owner, PSID user) { return owner && (EqualSid(owner, user) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid) || IsWellKnownSid(owner, WinLocalSystemSid)); }

std::wstring nameOf(PSID sid) {                           // " (PC\name)"
    wchar_t name[256], domain[256];
    DWORD n = 256, d = 256;
    SID_NAME_USE use;
    return LookupAccountSidW(nullptr, sid, name, &n, domain, &d, &use) ? L" (" + std::wstring(domain) + L"\\" + name + L")" : L"";
}

DWORD securityOf(HANDLE h, std::vector<uint8_t>& security) {
    constexpr SECURITY_INFORMATION kWhat = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    DWORD size = 0;
    security.resize(1024);
    for (int i = 0; i < 2; i++) {
        if (GetKernelObjectSecurity(h, kWhat, security.data(), (DWORD)security.size(), &size)) return 0;
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        security.resize(size);
    }
    return GetLastError();
}

bool isProtected(PSECURITY_DESCRIPTOR s) {
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision;
    return GetSecurityDescriptorControl(s, &control, &revision) && (control & SE_DACL_PROTECTED);
}

DWORD setList(HANDLE h, PACL acl, bool guarded) {
    SECURITY_DESCRIPTOR s;
    InitializeSecurityDescriptor(&s, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&s, TRUE, acl, FALSE);
    const SECURITY_DESCRIPTOR_CONTROL marks = SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED | (guarded ? SE_DACL_PROTECTED : 0);
    SetSecurityDescriptorControl(&s, marks, marks);
    return SetKernelObjectSecurity(h, DACL_SECURITY_INFORMATION, &s) ? 0 : GetLastError();
}

// The entries that were set there by hand, then ours
std::vector<uint8_t> withOurs(PACL old, PACL ours) {
    std::vector<uint8_t> data(sizeof(ACL) + (old ? old->AclSize : 0) + ours->AclSize);
    const auto acl = (PACL)data.data();
    InitializeAcl(acl, (DWORD)data.size(), ACL_REVISION_DS);
    auto each = [](PACL from, auto use) { for (DWORD i = 0; i < from->AceCount; i++) if (void* ace; GetAce(from, i, &ace)) use((ACE_HEADER*)ace); };
    if (old) each(old, [&](ACE_HEADER* a) {
        bool again = (a->AceFlags & INHERITED_ACE) != 0;  // of an earlier call that was stopped
        each(ours, [&](ACE_HEADER* o) { again = again || (o->AceSize == a->AceSize && !memcmp(o, a, o->AceSize)); });
        if (!again) AddAce(acl, ACL_REVISION_DS, MAXDWORD, a, a->AceSize);
    });
    each(ours, [&](ACE_HEADER* o) { AddAce(acl, ACL_REVISION_DS, MAXDWORD, o, o->AceSize); });
    return data;
}

// If an entry that is not inherited lets somebody else change something
bool letsOthers(PACL acl, PSID user) {
    for (DWORD i = 0; i < acl->AceCount; i++) {
        void* p;
        if (!GetAce(acl, i, &p)) continue;
        auto& a = *(ACCESS_ALLOWED_ACE*)p;
        if (a.Header.AceFlags & INHERITED_ACE || (a.Header.AceType != ACCESS_ALLOWED_ACE_TYPE && a.Header.AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE)) continue;
        if (a.Mask & ~(FILE_GENERIC_READ | FILE_GENERIC_EXECUTE | GENERIC_READ | GENERIC_EXECUTE) && !isTrusted(&a.SidStart, user) && !IsWellKnownSid(&a.SidStart, WinCreatorOwnerSid)) return true;
    }
    return false;
}

struct Repair {
    Progress& progress;
    PSID user;
    std::atomic<uint64_t> done = 0;
    std::atomic<bool> byHand = false;                     // others may have rights that stay
    std::mutex mutex;                                     // of the two below
    uint64_t failed = 0;
    std::wstring first;                                   // of those that failed

    // What is in the folder gets the rights that Windows would give it there if it were new. Entries that were set by hand stay
    void below(HANDLE dir, PSECURITY_DESCRIPTOR from, const std::wstring& path, bool alone = true) {
        std::vector<Entry> entries;
        if (list(dir, entries)) return miss(path);
        auto one = [&](const Entry& e, bool last) {
            std::vector<uint8_t> old;
            progress.check();
            done++;
            const auto at = joinPath(path, e.name);
            KeptHandle h;
            if (const auto error = openIn(dir, e.name, kChangeRights | (e.folder ? FILE_LIST_DIRECTORY : 0), h)) { if (!gone(error)) miss(at); return; }
            if (securityOf(h.get(), old)) { miss(at); return; }
            const bool folder = e.folder && isFolder(h.get());
            PSID owner = nullptr;
            BOOL standard, there = FALSE;
            const bool theirs = !GetSecurityDescriptorOwner(old.data(), &owner, &standard) || !isTrusted(owner, user);     // they can change the rights back
            if (theirs) miss(at);
            if (isProtected(old.data())) { byHand = true; return; }
            GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            PSECURITY_DESCRIPTOR made = nullptr;
            PACL acl = nullptr;
            if (!CreatePrivateObjectSecurityEx(from, old.data(), &made, nullptr, folder, SEF_DACL_AUTO_INHERIT | SEF_AVOID_PRIVILEGE_CHECK | SEF_AVOID_OWNER_CHECK, nullptr, &map)) { if (!theirs) miss(at); return; }
            std::unique_ptr<void, FreePrivate> kept(made);
            if (!GetSecurityDescriptorDacl(made, &there, &acl, &standard) || !there || !acl || setList(h.get(), acl, false)) { if (!theirs) miss(at); return; }
            if (letsOthers(acl, user)) byHand = true;
            if (folder) below(h.get(), made, at, last);
        };
        // WinSxS has 20,000 folders, and one thread takes minutes for them. The folders in it are done by the thread that has the one around them
        if (alone && entries.size() > 500) return forEachParallel(entries.size(), kRights, progress, [&](size_t i) { one(entries[i], false); });
        for (auto& e : entries) {
            one(e, alone);
            if (alone && progress.step) progress.step(kRights, done, 0);
        }
    }
    void miss(const std::wstring& path) { std::lock_guard lock(mutex); if (!failed++) first = path; }
};

// If a link above the open folder led to it. The path of the drive itself is looked up too, so a drive made with subst or for a share is no link. Nor are short names and another case
bool isBehindLink(HANDLE h, const std::wstring& dir) {
    const auto top = dir.substr(0, 3);
    HANDLE t = CreateFileW(top.c_str(), FILE_READ_ATTRIBUTES, kAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (t == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot read", top, GetLastError()));
    KeptHandle kept(t);
    std::wstring full(32768, L'\0');
    const DWORD n = GetLongPathNameW(longPath(dir).c_str(), full.data(), (DWORD)full.size());
    full = n && n < full.size() ? full.substr(0, n) : longPath(dir);
    return !NoCaseEqual()(finalPath(h, dir, VOLUME_NAME_NT), joinPath(finalPath(t, top, VOLUME_NAME_NT), full.substr(longPath(top).size())));
}

}

KeptHandle guardFolder(const std::wstring& dir, Progress& progress) {
    auto say = [&](const std::string& text) { if (progress.log) progress.log(wide(text)); };
    auto refuse = [&](const std::string& why) { throw Error(utf8(dir) + why + " Choose other folders: in Settings, and for the WIM on Apply."); };
    auto me = thisUser();
    const PSID user = me.empty() ? nullptr : me.data();
    LPWSTR sid = nullptr;
    if (!user || !ConvertSidToStringSidW(user, &sid)) return say(errorText("Cannot set the rights of", dir, GetLastError())), nullptr;
    Security text(sid);
    PSECURITY_DESCRIPTOR s = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW((L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + std::wstring(sid) + L")(A;OICI;0x1200a9;;;BU)").c_str(), SDDL_REVISION_1, &s, nullptr);
    if (!s) return say(errorText("Cannot set the rights of", dir, GetLastError())), nullptr;
    Security wanted(s);

    const auto cut = dir.rfind(L'\\');
    makeDirs(dir.substr(0, cut == 2 ? 3 : cut));
    SECURITY_ATTRIBUTES with{sizeof with, s, FALSE};
    if (!CreateDirectoryW(longPath(dir).c_str(), &with) && GetLastError() != ERROR_ALREADY_EXISTS) throw Error(errorText("Cannot create", dir, GetLastError()));

    auto open = [&](DWORD access, DWORD share) {
        HANDLE h = CreateFileW(longPath(dir).c_str(), access, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        const auto error = GetLastError();
        KeptHandle kept(h == INVALID_HANDLE_VALUE ? nullptr : h);
        SetLastError(error);
        return kept;
    };
    auto held = open(READ_CONTROL | FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (held && isBehindLink(held.get(), dir)) refuse(" cannot be used: there is a link in its path, which another user of this PC could turn to another place.");
    std::vector<uint8_t> old;
    DWORD error = held ? securityOf(held.get(), old) : GetLastError();
    if (error == ERROR_ACCESS_DENIED) refuse(" cannot be used: Windows does not let you in. It may belong to another user of this PC.");
    if (error) return say(errorText("Cannot read the rights of", dir, error)), std::move(held);
    PSID owner = nullptr;
    BOOL standard, there = FALSE;
    if (!GetSecurityDescriptorOwner(old.data(), &owner, &standard) || !isTrusted(owner, user)) refuse(" belongs to another user of this PC" + /* withoutNames in diag.cpp knows this text */ (owner ? utf8(nameOf(owner)) : "") + ", who can change what is in it.");
    if (!isFolder(held.get())) return say(utf8(dir) + " is a link. Its rights stay as they are."), std::move(held);
    if (!open(FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, kAll) && GetLastError() == ERROR_ACCESS_DENIED) refuse(" cannot be used: you may only read there. It may be meant for another user of this PC.");
    if (isProtected(old.data())) return held;

    // First without the mark "protected", which comes when all is done: so a Cancel or a crash in between is noticed
    const auto change = open(kChangeRights | FILE_LIST_DIRECTORY, kAll);
    if (!change) return say(errorText("Other users of this PC can change files in it, because its rights cannot be set:", dir, GetLastError())), std::move(held);
    PACL acl = nullptr, ours = nullptr;
    GetSecurityDescriptorDacl(old.data(), &there, &acl, &standard);
    GetSecurityDescriptorDacl(s, &there, &ours, &standard);
    auto merged = withOurs(acl, ours);
    std::vector<uint8_t> now;
    if ((error = setList(change.get(), (PACL)merged.data(), false)) == 0) error = securityOf(change.get(), now);
    if (error) return say(errorText("Other users of this PC can change files in it, because its rights cannot be set:", dir, error)), std::move(held);
    Repair repair{progress, user};
    repair.byHand = letsOthers((PACL)merged.data(), user);
    repair.below(change.get(), now.data(), dir);
    error = setList(change.get(), (PACL)merged.data(), true);
    say(error ? errorText("Cannot set the rights of", dir, error)
              : (repair.byHand || repair.failed ? "The rights of " + utf8(dir) + " are set." : "Other users of this PC can read " + utf8(dir) + ", and not change it any more.")
                    + (repair.byHand ? " Those that were set by hand stay, and may let other users change something in it." : "") + " Files and folders in it: " + std::to_string(repair.done));
    if (repair.failed && progress.warn) progress.warn(wide("Another user of this PC may still be able to change files or folders in " + utf8(dir) + ": " + std::to_string(repair.failed) + ". The first is " + utf8(repair.first)));
    return held;
}

}
