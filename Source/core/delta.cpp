#include "delta.h"
#include "components.h"
#include <windows.h>
#include <msdelta.h>
#include <compressapi.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace forge {

namespace {

struct DeltaApi {
    decltype(&ApplyDeltaB) apply;
    decltype(&DeltaFree) free;
};

const DeltaApi& deltaApi() {
    static const DeltaApi api = [] {
        // A part of Windows 11. It may not be passed on, so it does not come with the program; on a Windows without it, one in Tools is used
        std::wstring path = L"UpdateCompression.dll";
        HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto error = GetLastError();
        if (!m) m = LoadLibraryExW(toolPath(path.c_str()).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m) throw Error(errorText("Cannot load", path, error) + ". It is a part of Windows 11 24H2 and newer. Run this program on such a PC.");
        DeltaApi a{(decltype(&ApplyDeltaB))GetProcAddress(m, "ApplyDeltaB"), (decltype(&DeltaFree))GetProcAddress(m, "DeltaFree")};
        if (!a.apply || !a.free) throw Error(utf8(path) + " has no delta functions.");
        return a;
    }();
    return api;
}

bool sameHash(const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; }

std::vector<uint8_t> readPiece(const Job& j) {
    HANDLE h = CreateFileW(longPath(j.source).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot open", j.source, GetLastError()));
    std::unique_ptr<void, decltype(&CloseHandle)> file(h, CloseHandle);
    LARGE_INTEGER size, at;
    if (!GetFileSizeEx(h, &size)) throw Error(errorText("Cannot read", j.source, GetLastError()));
    // Compared before anything is allocated: offset and length come from the update
    if (j.offset > (uint64_t)size.QuadPart || j.length > (uint64_t)size.QuadPart - j.offset) throw Error("update file is cut short");
    at.QuadPart = (LONGLONG)j.offset;
    if (!SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) throw Error(errorText("Cannot read", j.source, GetLastError()));
    std::vector<uint8_t> data(j.length);
    for (size_t done = 0; done < data.size();) {
        DWORD n = 0;
        if (!ReadFile(h, data.data() + done, (DWORD)(data.size() - done), &n, nullptr)) throw Error(errorText("Cannot read", j.source, GetLastError()));
        if (!n) throw Error("update file is cut short");          // it shrank while we read
        done += n;
    }
    return data;
}

void save(Job& j, std::span<const uint8_t> whole) {
    auto folder = std::filesystem::path(longPath(j.target)).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) throw Error(errorText("Cannot create", folder.wstring(), ec.value()));
    try { writeFile(j.target, whole); }
    catch (...) { std::filesystem::remove(longPath(j.target), ec); throw; }           // no half-written target
    j.size = whole.size();
}

// The delta in a file of an f, n or r folder: 4 bytes come before it. Empty if there is none
std::span<const uint8_t> deltaIn(std::span<const uint8_t> packed) {
    if (packed.size() < 8 || packed[4] != 'P' || packed[5] != 'A') return {};
    return packed.subspan(4);
}

// Tries the bases as they are, oldest first, and only then turned back into the original. One base in memory at a time
bool anyBase(const Job& j, const std::function<bool(std::vector<uint8_t>&)>& fits) {
    for (auto& b : j.bases)
        if (auto whole = unpackStored(readFile(b.file)); whole && fits(*whole)) return true;
    for (auto& b : j.bases) {
        if (b.reverse.empty()) continue;
        std::vector<uint8_t> packed;
        try { packed = readFile(b.reverse); } catch (const Error&) { continue; }       // without it this base does not fit, as before
        auto delta = deltaIn(packed);
        if (delta.empty()) continue;
        auto whole = unpackStored(readFile(b.file));
        if (whole) whole = applyDelta(*whole, delta);
        if (whole && fits(*whole)) return true;
    }
    return false;
}

// Script RepairDelta.Do. A failed check throws; only a file that passed every check is written
void rebuild(Job& j) {
    if (j.kind == Kind::Unchanged) {
        j.baseMissing = !anyBase(j, [&](auto& same) {
            if (sha256(same) != j.finalHash) return false;
            save(j, same);
            return true;
        });
        return;
    }
    auto packed = readPiece(j);
    if (!j.packedHash.empty() && !sameHash(sha256(packed), j.packedHash)) throw Error("does not match Microsoft's hash");
    if (j.unpack) {
        auto unpacked = applyDelta({}, packed);
        if (!unpacked) throw Error("could not be unpacked");
        packed = std::move(*unpacked);
    }
    if (!j.fileHash.empty() && !sameHash(sha256(packed), j.fileHash)) throw Error("unpacked file does not match Microsoft's hash");
    std::optional<std::vector<uint8_t>> whole;
    if (j.kind == Kind::Whole) whole = std::move(packed);
    else {
        auto delta = deltaIn(packed);
        if (delta.empty()) throw Error("unknown delta format");
        if (j.kind == Kind::NoBase) whole = applyDelta({}, delta);
        else {
            j.baseMissing = !anyBase(j, [&](auto& base) {
                whole = applyDelta(base, delta);
                auto right = [&](auto& f) { return sha256(f) == j.finalHash; };
                // Another base may give the right file. Or this one is that file: the packed copy that the update is to replace
                if (!j.finalHash.empty() && !(whole && right(*whole))) whole = right(base) ? std::optional(std::move(base)) : std::nullopt;
                if (whole) save(j, *whole);
                return whole.has_value();
            });
            return;
        }
    }
    if (!whole) throw Error("could not be rebuilt");
    if (!j.finalHash.empty() && sha256(*whole) != j.finalHash) throw Error("rebuilt file does not match the hash in its manifest");
    save(j, *whole);
}

}

// With the two escapes file names can have
std::string attribute(std::string_view tag, std::string_view name) {
    std::string key = std::string(name) + "=\"";
    for (size_t at = tag.find(key); at != tag.npos; at = tag.find(key, at + 1)) {
        if (at > 0 && (isalnum((unsigned char)tag[at - 1]) || tag[at - 1] == '_')) continue;     // sourcename= is not name=
        size_t start = at + key.size(), end = tag.find('"', start);
        if (end == tag.npos) break;
        if (end == start) continue;
        std::string value;
        for (size_t i = start; i < end;) {
            if (tag.substr(i, 5) == "&amp;" && i + 5 <= end) { value += '&'; i += 5; }
            else if (tag.substr(i, 6) == "&apos;" && i + 6 <= end) { value += '\''; i += 6; }
            else value += tag[i++];
        }
        return value;
    }
    return "";
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

size_t findTag(std::string_view x, std::string_view tag, size_t from) {
    for (size_t at = x.find(tag, from); at != x.npos; at = x.find(tag, at + 1))
        if (at + tag.size() < x.size() && isSpace(x[at + tag.size()])) return at + tag.size();
    return x.npos;
}

std::optional<std::vector<uint8_t>> applyDelta(std::span<const uint8_t> base, std::span<const uint8_t> delta) {
    const DeltaApi& api = deltaApi();
    DELTA_INPUT s{}, d{};
    if (!base.empty()) { s.lpcStart = base.data(); s.uSize = base.size(); }
    d.lpcStart = delta.data(); d.uSize = delta.size();
    DELTA_OUTPUT o{};
    if (!api.apply(DELTA_FLAG_NONE, s, d, &o)) return std::nullopt;
    std::unique_ptr<void, decltype(api.free)> output(o.lpStart, api.free);
    auto p = static_cast<const uint8_t*>(o.lpStart);
    return std::vector<uint8_t>(p, p + o.uSize);
}

// "DCS\1", number of blocks, size of all; per block: size of what follows, size when unpacked, data. Every number may be wrong
std::optional<std::vector<uint8_t>> unpackStored(std::vector<uint8_t> stored) {
    if (stored.size() < 4 || memcmp(stored.data(), "DCS\x01", 4)) return stored;
    size_t at = 4;
    auto left = [&] { return stored.size() - at; };
    auto number = [&] { uint32_t n; memcpy(&n, &stored[at], 4); at += 4; return n; };
    if (left() < 8) return std::nullopt;
    const uint32_t blocks = number(), total = number();
    const uint32_t maxTotal = 1u << 30, maxBlock = 64u << 20;       // Windows makes blocks of 1 MB
    if (total > maxTotal) return std::nullopt;
    DECOMPRESSOR_HANDLE h = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS | COMPRESS_RAW, nullptr, &h)) throw Error(errorText("Cannot unpack", L"LZMS", GetLastError()));
    std::unique_ptr<std::remove_pointer_t<DECOMPRESSOR_HANDLE>, decltype(&CloseDecompressor)> decompressor(h, CloseDecompressor);
    std::vector<uint8_t> whole;                           // grows with each good block, so a wrong total costs nothing
    for (uint32_t i = 0; i < blocks; i++) {
        if (left() < 8) return std::nullopt;
        const uint32_t n = number(), size = number();
        if (n < 4 || n - 4 > left() || size > maxBlock || size > total - whole.size()) return std::nullopt;
        const size_t length = n - 4, start = whole.size();
        if (length == size) whole.insert(whole.end(), stored.begin() + at, stored.begin() + at + length);
        else {
            whole.resize(start + size);
            SIZE_T got = 0;
            if (!Decompress(h, stored.data() + at, length, whole.data() + start, size, &got) || got != size) return std::nullopt;
        }
        at += length;
    }
    if (left() || whole.size() != total) return std::nullopt;
    return whole;
}

void runJobs(std::vector<Job>& jobs, Progress& progress) {
    deltaApi();                                           // a missing library is one error, not one per job
    forEachParallel(jobs.size(), L"Rebuilding files", progress, [&](size_t i) {
        try { rebuild(jobs[i]); } catch (const std::exception& e) { jobs[i].error = e.what(); }
    });
}

void forEachParallel(size_t count, const wchar_t* step, Progress& progress, const std::function<void(size_t)>& work) {
    std::atomic<size_t> next = 0;
    std::atomic<bool> failed = false;
    size_t done = 0;
    std::mutex mutex;
    std::exception_ptr stop;
    auto worker = [&] {
        try {
            while (!failed) {
                progress.check();
                size_t i = next++;
                if (i >= count) return;
                work(i);
                std::lock_guard lock(mutex);              // Progress::step from one thread at a time
                if (progress.step) progress.step(step, ++done, count);
            }
        }
        catch (...) {
            std::lock_guard lock(mutex);
            if (!stop) stop = std::current_exception();
            failed = true;
        }
    };
    {
        std::vector<std::jthread> threads;                // joined when the block ends, also if starting one throws
        size_t cores = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), count);
        for (size_t i = 0; i < cores; i++) threads.emplace_back(worker);
    }
    if (stop) std::rethrow_exception(stop);
}

std::wstring wcpDll(const std::wstring& winsxs, const std::vector<std::wstring>& components) {
    const std::wstring stack = L"amd64_microsoft-windows-servicingstack_";
    auto isStack = [&](const std::wstring& name) { return NoCaseEqual()(name.substr(0, stack.size()), stack); };
    std::vector<std::pair<Version, std::wstring>> found;
    for (auto& name : components) if (isStack(name)) if (auto c = parseComponent(name)) found.emplace_back(c->version, name);
    std::ranges::sort(found, std::greater());
    std::error_code ec, ignored;
    for (auto& [version, folder] : found) {
        auto path = joinPath(winsxs, folder + L"\\wcp.dll");
        if (fs::exists(longPath(path), ignored) && !isCompressed(path)) return path;
    }
    wchar_t windows[MAX_PATH];
    std::wstring sxs(windows, GetSystemWindowsDirectoryW(windows, MAX_PATH));
    sxs += L"\\WinSxS\\";
    for (fs::directory_iterator it(sxs, ec), end; !ec && it != end; it.increment(ec))
        if (isStack(it->path().filename().wstring()) && fs::exists(it->path() / L"wcp.dll", ignored)) return (it->path() / L"wcp.dll").wstring();
    throw Error("There is no wcp.dll in the repair source or in this PC's Windows folder. It is needed to read the manifests.");
}

std::vector<uint8_t> manifestBase(const std::wstring& wcpDll) {
    HMODULE m = LoadLibraryExW(longPath(wcpDll).c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);     // data only: none of its code runs
    if (!m) throw Error(errorText("Could not open", wcpDll, GetLastError()));
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module(m, FreeLibrary);
    HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(614));
    if (!r) throw Error("No manifest base in " + utf8(wcpDll));
    HGLOBAL loaded = LoadResource(m, r);
    auto p = loaded ? static_cast<const uint8_t*>(LockResource(loaded)) : nullptr;
    if (!p) throw Error("No manifest base in " + utf8(wcpDll));
    return std::vector<uint8_t>(p, p + SizeofResource(m, r));
}

std::optional<Manifest> readManifest(const std::wstring& path, std::span<const uint8_t> base) {
    std::vector<uint8_t> b;
    try { b = readFile(path); } catch (const Error&) { return std::nullopt; }
    if (b.size() > 8 && b[0] == 'D' && b[1] == 'C' && b[2] == 'M') {
        auto plain = applyDelta(base, std::span<const uint8_t>(b).subspan(4));
        if (!plain) return std::nullopt;
        b = std::move(*plain);
    }
    std::string_view x(reinterpret_cast<const char*>(b.data()), b.size());
    Manifest m;
    if (size_t at = findTag(x, "<assemblyIdentity", 0); at != x.npos) {
        auto identity = x.substr(at, x.find('>', at) - at);
        m.name = wide(attribute(identity, "name"));
        m.language = wide(attribute(identity, "language"));
    }
    bool noClose = false;                                 // once there is no </file>, searching again for it is quadratic
    for (size_t at = findTag(x, "<file", 0); at != x.npos;) {
        size_t close = x.find('>', at);
        if (close == x.npos) break;
        std::string_view tag = x.substr(at, close - at), body;
        size_t end = close + 1;
        if (!tag.ends_with('/')) {                        // else self-closing: no hash
            size_t last = noClose ? x.npos : x.find("</file>", end);
            if (last == x.npos) { noClose = true; at = findTag(x, "<file", at); continue; }
            body = x.substr(end, last - end);
            end = last + 7;
        }
        std::string name = attribute(tag, "name");
        if (!name.empty()) {
            std::string hash;
            if (size_t d = body.find("DigestValue"); d != body.npos)
                if (size_t from = body.find('>', d); from != body.npos) {
                    std::string digest;
                    for (char c : body.substr(from + 1, body.find('<', from) - from - 1)) if (!isSpace(c)) digest += c;
                    hash = base64ToHex(digest);
                    // A digest that is there but not Base64 must stop the load: without it the file would be taken unchecked
                    if (hash.empty() && !digest.empty()) return std::nullopt;
                }
            m.files[wide(name)] = hash.size() == 64 ? hash : "";
        }
        at = findTag(x, "<file", end);
    }
    return m;
}

}
