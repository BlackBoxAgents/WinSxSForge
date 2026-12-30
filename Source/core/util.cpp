#include "util.h"
#include <windows.h>
#include <bcrypt.h>
#include <restartmanager.h>
#include <winternl.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <set>
#include <thread>

#pragma comment(lib, "ntdll")
extern "C" NTSTATUS NTAPI NtQueryInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);

namespace forge {

void (*faultPoint)(const wchar_t*) = [](const wchar_t*) {};

void Progress::check() const { if (cancel) throw Cancelled{}; }

std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

std::string utf8(std::wstring_view w) {
    if (w.empty()) return {};
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

namespace {
wchar_t fold(wchar_t c) {
    if (c < 0x80) return (c >= L'a' && c <= L'z') ? (wchar_t)(c - 32) : c;
    wchar_t r = c;
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, &c, 1, &r, 1, nullptr, nullptr, 0);
    return r;
}
}

size_t NoCaseHash::operator()(const std::wstring& s) const {
    size_t h = 14695981039346656037ull;
    for (wchar_t c : s) h = (h ^ fold(c)) * 1099511628211ull;
    return h;
}

bool NoCaseEqual::operator()(const std::wstring& a, const std::wstring& b) const {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](wchar_t x, wchar_t y) { return fold(x) == fold(y); });
}

std::wstring joinPath(std::wstring_view dir, std::wstring_view name) {
    return std::wstring(dir) + (dir.ends_with(L'\\') ? L"" : L"\\") + std::wstring(name);
}

std::string errorText(const char* what, const std::wstring& path, unsigned long code) {
    const bool held = code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION;
    return std::string(what) + " " + utf8(path) + (held ? ": it is open in another program" : "") + " (Windows error " + std::to_string(code) + ")";
}

std::wstring longPath(std::wstring_view p) {
    if (p.starts_with(L"\\\\?\\")) return std::wstring(p);
    if (p.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + std::wstring(p.substr(2));
    return L"\\\\?\\" + std::wstring(p);
}

std::wstring toolPath(const wchar_t* file) {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size()));
    path.replace(path.rfind(L'\\'), path.npos, std::wstring(L"\\Tools\\") + file);
    return path;
}

bool isSafeRelative(std::wstring_view p) {
    if (p.empty() || p.find_first_of(std::wstring_view(L":\0", 2)) != p.npos || p[0] == L'\\' || p[0] == L'/') return false;
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find_first_of(L"\\/", start);
        if (end == p.npos) end = p.size();
        if (p.substr(start, end - start) == L"..") return false;
        start = end + 1;
    }
    return true;
}

namespace {

std::string lastError(const char* what, const std::wstring& path) { return errorText(what, path, GetLastError()); }

// Incremental BCrypt hash; fails loudly because a wrong hash would let a bad file through
class Hash {
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE h_ = nullptr;
    ULONG size_ = 0;
public:
    explicit Hash(LPCWSTR algorithm) {
        ULONG got = 0;
        if (BCryptOpenAlgorithmProvider(&alg_, algorithm, nullptr, 0) < 0 ||
            BCryptGetProperty(alg_, BCRYPT_HASH_LENGTH, (PUCHAR)&size_, sizeof size_, &got, 0) < 0 ||
            BCryptCreateHash(alg_, &h_, nullptr, 0, nullptr, 0, 0) < 0) {
            this->~Hash();
            throw Error("Hashing is not available on this computer.");
        }
    }
    ~Hash() { if (h_) BCryptDestroyHash(h_); if (alg_) BCryptCloseAlgorithmProvider(alg_, 0); h_ = nullptr; alg_ = nullptr; }
    Hash(const Hash&) = delete;
    Hash& operator=(const Hash&) = delete;
    void add(const uint8_t* data, size_t n) { if (n && BCryptHashData(h_, (PUCHAR)data, (ULONG)n, 0) < 0) throw Error("Hashing failed."); }
    std::string finish() {
        std::vector<uint8_t> d(size_);
        if (BCryptFinishHash(h_, d.data(), size_, 0) < 0) throw Error("Hashing failed.");
        static const char hex[] = "0123456789ABCDEF";
        std::string s;
        for (uint8_t b : d) { s += hex[b >> 4]; s += hex[b & 15]; }
        return s;
    }
};

struct HandleCloser { void operator()(HANDLE h) const { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); } };
using File = std::unique_ptr<void, HandleCloser>;

File openRead(const std::wstring& path) {
    File f(CreateFileW(longPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (f.get() == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        f.release();
        if (error != ERROR_SHARING_VIOLATION) throw Error(errorText("Cannot open", path, error));
        const auto who = usedBy({path});
        throw InTheWay(errorText("Cannot open", path, error) + ". " + (who.empty() ? "Another program" : utf8(who)) + " has it open");
    }
    return f;
}

std::string hashFile(LPCWSTR algorithm, const std::wstring& path, const Progress* progress) {
    File f = openRead(path);
    LARGE_INTEGER size{};
    GetFileSizeEx(f.get(), &size);
    Hash h(algorithm);
    std::vector<uint8_t> buf(1 << 20);
    uint64_t done = 0;
    for (;;) {
        if (progress) progress->check();
        DWORD n = 0;
        if (!ReadFile(f.get(), buf.data(), (DWORD)buf.size(), &n, nullptr)) throw Error(lastError("Cannot read", path));
        if (!n) break;
        h.add(buf.data(), n);
        done += n;
        if (progress && progress->step) progress->step(path, done, (uint64_t)size.QuadPart);
    }
    return h.finish();
}

}

std::string sha256File(const std::wstring& path, const Progress* progress) { return hashFile(BCRYPT_SHA256_ALGORITHM, path, progress); }
std::string sha1File(const std::wstring& path, const Progress* progress) { return hashFile(BCRYPT_SHA1_ALGORITHM, path, progress); }

std::string sha256(std::span<const uint8_t> data) {
    Hash h(BCRYPT_SHA256_ALGORITHM);
    h.add(data.data(), data.size());
    return h.finish();
}

std::string base64ToHex(std::string_view s) {
    static const std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (s.empty() || s.size() % 4) return "";
    size_t pad = s.ends_with("==") ? 2 : s.ends_with("=") ? 1 : 0;
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    uint32_t acc = 0; int bits = 0;
    for (size_t i = 0; i < s.size() - pad; i++) {
        size_t v = alphabet.find(s[i]);
        if (v == alphabet.npos) return "";
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; uint8_t b = (acc >> bits) & 0xFF; out += hex[b >> 4]; out += hex[b & 15]; }
    }
    return out;
}

// Only "not found" means no file; any other error means we cannot tell, and must not read it as "empty"
bool present(const std::wstring& path) {
    if (GetFileAttributesW(longPath(path).c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
    throw Error(errorText("Cannot check", path, error));
}

bool isLink(const std::wstring& path) {
    DWORD a = GetFileAttributesW(longPath(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool isInUse(unsigned long error) { return error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION; }

namespace {

// The programs that have a folder itself open, such as a console that is in it. The Restart Manager does not know them
std::set<std::wstring> holdersOf(const std::wstring& folder) {
    std::set<std::wstring> names;
    HANDLE h = CreateFileW(longPath(folder).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return names;
    struct { ULONG count; ULONG_PTR ids[256]; } used{};
    IO_STATUS_BLOCK io{};
    const auto status = NtQueryInformationFile(h, &io, &used, sizeof used, (FILE_INFORMATION_CLASS)47);        // FileProcessIdsUsingFileInformation
    CloseHandle(h);
    if (status < 0) return names;
    for (ULONG i = 0; i < std::min<ULONG>(used.count, (ULONG)std::size(used.ids)); i++) if (used.ids[i] != GetCurrentProcessId()) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)used.ids[i]);
        if (!p) continue;
        std::wstring file(32768, L'\0');
        DWORD n = (DWORD)file.size();
        if (QueryFullProcessImageNameW(p, 0, file.data(), &n)) names.insert(std::filesystem::path(file.substr(0, n)).filename().wstring());
        CloseHandle(p);
    }
    return names;
}

}

std::wstring usedBy(const std::vector<std::wstring>& paths) {
    // It is asked about files, not about folders. shortcut: the first 2000 of them, which is more than one component has. More if whole folders are ever asked about
    std::vector<std::wstring> files;
    auto add = [&](std::wstring path) {
        // It does not know the long form
        if (path.starts_with(L"\\\\?\\UNC\\")) path = L"\\\\" + path.substr(8);
        else if (path.starts_with(L"\\\\?\\")) path.erase(0, 4);
        files.push_back(std::move(path));
    };
    for (auto& p : paths) {
        std::error_code ec;
        if (!std::filesystem::is_directory(longPath(p), ec)) { add(p); continue; }
        for (std::filesystem::recursive_directory_iterator i(longPath(p), ec), end; !ec && i != end && files.size() < 2000; i.increment(ec)) if (!i->is_directory(ec)) add(i->path().wstring());
    }
    std::wstring names;
    DWORD session = 0;
    wchar_t key[CCH_RM_SESSION_KEY + 1]{};
    auto holders = [&] {
        std::set<std::wstring> all;
        std::error_code ec;
        for (auto& p : paths) if (std::filesystem::is_directory(longPath(p), ec)) all.merge(holdersOf(p));
        std::wstring text;
        for (auto& n : all) text += (text.empty() ? L"" : L", ") + n;
        return text;
    };
    if (files.empty() || RmStartSession(&session, 0, key)) return holders();
    std::vector<LPCWSTR> asked;
    for (auto& f : files) asked.push_back(f.c_str());
    if (!RmRegisterResources(session, (UINT)asked.size(), asked.data(), 0, nullptr, 0, nullptr)) {
        std::vector<RM_PROCESS_INFO> found(8);
        DWORD error = ERROR_MORE_DATA, reasons = 0;
        UINT n = 0;
        for (int tries = 0; tries < 5 && error == ERROR_MORE_DATA; tries++) {
            UINT needed = 0;
            n = (UINT)found.size();
            error = RmGetList(session, &needed, &n, found.data(), &reasons);
            if (error == ERROR_MORE_DATA) found.resize(needed + 8);
        }
        std::set<std::wstring> each;
        if (!error) for (UINT i = 0; i < n; i++) if (*found[i].strAppName && each.insert(found[i].strAppName).second) names += (names.empty() ? L"" : L", ") + std::wstring(found[i].strAppName);
    }
    RmEndSession(session);
    return names.empty() ? holders() : names;
}

unsigned long moveFile(const std::wstring& from, const std::wstring& to, unsigned long flags, int seconds) {
    for (auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);; std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
        if (MoveFileExW(longPath(from).c_str(), longPath(to).c_str(), flags)) return 0;
        DWORD error = GetLastError();
        if (!isInUse(error) || std::chrono::steady_clock::now() > until) return error;
    }
}

void requireReplaceable(const std::wstring& file) {
    DWORD a = GetFileAttributesW(longPath(file).c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return;             // if it cannot be told, the renaming at the end says why
    if (a & FILE_ATTRIBUTE_DIRECTORY) throw Error("There is a folder with the name " + utf8(file) + ". Choose another name.");
    if (a & FILE_ATTRIBUTE_READONLY) throw Error(utf8(file) + " is read-only, so it is not replaced.");
    File f(CreateFileW(longPath(file).c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (f.get() != INVALID_HANDLE_VALUE) return;
    DWORD error = GetLastError();
    f.release();
    if (error != ERROR_SHARING_VIOLATION) throw Error(errorText("Cannot replace", file, error));
    const auto who = usedBy({file});
    throw InTheWay(utf8(file) + " is in use now" + (who.empty() ? "" : " by " + utf8(who)) + ", so it cannot be replaced. Close what reads it, or choose another name.");
}

std::vector<uint8_t> readFile(const std::wstring& path) {
    File f = openRead(path);
    LARGE_INTEGER size{};
    GetFileSizeEx(f.get(), &size);
    std::vector<uint8_t> data((size_t)size.QuadPart);
    for (size_t at = 0; at < data.size();) {
        DWORD n = 0;
        if (!ReadFile(f.get(), data.data() + at, (DWORD)std::min<size_t>(data.size() - at, 1u << 30), &n, nullptr) || !n)
            throw Error(lastError("Cannot read", path));
        at += n;
    }
    return data;
}

namespace {
File create(const std::wstring& path, std::span<const uint8_t> data) {
    File f(CreateFileW(longPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (f.get() == INVALID_HANDLE_VALUE) { f.release(); throw Error(lastError("Cannot create", path)); }
    for (size_t at = 0; at < data.size();) {
        DWORD n = 0;
        if (!WriteFile(f.get(), data.data() + at, (DWORD)std::min<size_t>(data.size() - at, 1u << 30), &n, nullptr))
            throw Error(lastError("Cannot write", path));
        at += n;
    }
    return f;
}
}

void writeFile(const std::wstring& path, std::span<const uint8_t> data) { create(path, data); }

void writeFlushed(const std::wstring& path, std::string_view text) {
    File f = create(path, {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    if (!FlushFileBuffers(f.get())) throw Error(lastError("Cannot write", path));
    faultPoint(L"flushed");
}

std::string withChecksum(std::string lines) { return lines + sha256({reinterpret_cast<const uint8_t*>(lines.data()), lines.size()}) + "\n"; }

std::optional<std::string_view> checkedLines(std::string_view text) {
    const size_t last = 64 + 1;                           // SHA-256 in hex and the line end
    if (text.size() < last) return std::nullopt;
    auto lines = text.substr(0, text.size() - last);
    if ((!lines.empty() && !lines.ends_with('\n')) || withChecksum(std::string(lines)) != text) return std::nullopt;
    return lines;
}

void requireSpace(const std::wstring& dir, uint64_t needed) {
    ULARGE_INTEGER free;
    if (!GetDiskFreeSpaceExW(joinPath(longPath(dir), L"").c_str(), &free, nullptr, nullptr)) throw Error(lastError("Cannot read the free space of", dir));
    if (free.QuadPart >= needed) return;
    char sizes[96];
    snprintf(sizes, sizeof sizes, "%.1f GB needed, %.1f GB free.", needed / 1073741824.0, free.QuadPart / 1073741824.0);
    throw Error("There is not enough space on the disk of " + utf8(dir) + ": " + sizes);
}

std::wstring volumeOf(const std::wstring& dir) {
    std::wstring volume(dir.size() + 2, L'\0');
    if (!GetVolumePathNameW(dir.c_str(), volume.data(), (DWORD)volume.size())) return dir;
    return volume.c_str();
}

std::string diskFullText(const std::wstring& dir, unsigned long windowsError, uint64_t fullBelow) {
    ULARGE_INTEGER free;
    if (!GetDiskFreeSpaceExW(joinPath(longPath(dir), L"").c_str(), &free, nullptr, nullptr)) return "";
    if (windowsError != ERROR_DISK_FULL && windowsError != ERROR_HANDLE_DISK_FULL && free.QuadPart >= fullBelow) return "";
    char size[48];
    snprintf(size, sizeof size, " is full (%.1f MB free).", free.QuadPart / 1048576.0);
    return "The disk " + utf8(volumeOf(dir)) + size;
}

std::string firstBytes(const std::wstring& path) {
    File f = openRead(path);
    char b[4]; DWORD n = 0;
    if (!ReadFile(f.get(), b, 4, &n, nullptr)) throw Error(lastError("Cannot read", path));
    return {b, n};
}

bool isCompressed(const std::wstring& path) {
    auto b = firstBytes(path);
    // DCS, DCD, DCN... followed by 0x01: component store compression
    return b.size() == 4 && b[0] == 'D' && b[1] == 'C' && b[3] == 1;
}

}
