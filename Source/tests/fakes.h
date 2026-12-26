// What more than one test file needs to fake an update or to interrupt a load
#pragma once
#include "test.h"
#include "wim.h"
#include <windows.h>
#include <wincrypt.h>
#include <msdelta.h>
#include <compressapi.h>
#include <wimlib.h>
#include <functional>
#include <memory>
#include <map>
#include <stdexcept>
#include <string_view>

using Bytes = std::vector<uint8_t>;
inline Bytes bytes(std::string_view s) { return {s.begin(), s.end()}; }

// As a manifest names a file with this content, with its SHA-256 in Base64
inline std::string listed(const std::string& name, std::string_view content) {
    const auto hex = forge::sha256(bytes(content));
    Bytes raw;
    for (size_t i = 0; i < hex.size(); i += 2) raw.push_back((uint8_t)std::stoi(hex.substr(i, 2), nullptr, 16));
    char text[64];
    DWORD n = sizeof text;
    if (!CryptBinaryToStringA(raw.data(), (DWORD)raw.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text, &n)) throw std::runtime_error("CryptBinaryToString failed");
    return "<file name=\"" + name + "\"><hash><dsig:DigestValue>" + text + "</dsig:DigestValue></hash></file>";
}
inline std::string listing(const std::string& name, std::string_view content) { return "<assembly>" + listed(name, content) + "</assembly>"; }

// Microsoft's own CreateDeltaB, as the script's test uses it: file type 1, hash 0x8003. With hash 0 a delta does not notice a wrong base
inline Bytes makeDelta(std::string_view base, std::string_view target, ALG_ID hash = 0x8003) {
    DELTA_INPUT s{}, t{}, none{};
    if (!base.empty()) { s.lpcStart = base.data(); s.uSize = base.size(); }
    t.lpcStart = target.data(); t.uSize = target.size();
    DELTA_OUTPUT out{};
    if (!CreateDeltaB(DELTA_FILE_TYPE_RAW, 0, 0, s, t, none, none, none, nullptr, hash, &out)) throw std::runtime_error("CreateDeltaB failed");
    auto p = static_cast<const uint8_t*>(out.lpStart);
    Bytes result(p, p + out.uSize);
    DeltaFree(out.lpStart);
    return result;
}
// What the update stores before a delta: 4 bytes the script skips
inline Bytes withPrefix(Bytes delta) { delta.insert(delta.begin(), {1, 2, 3, 4}); return delta; }

inline void putNumber(Bytes& out, size_t n) { for (int i = 0; i < 4; i++) out.push_back((uint8_t)(n >> 8 * i)); }
// A packed file of the component store. A block that LZMS does not make smaller is stored as it is
inline Bytes makeDcs(const std::vector<std::string>& blocks) {
    COMPRESSOR_HANDLE h = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS | COMPRESS_RAW, nullptr, &h)) throw std::runtime_error("CreateCompressor failed");
    std::unique_ptr<std::remove_pointer_t<COMPRESSOR_HANDLE>, decltype(&CloseCompressor)> compressor(h, CloseCompressor);
    size_t total = 0;
    for (auto& b : blocks) total += b.size();
    Bytes out = bytes("DCS\x01");
    putNumber(out, blocks.size()); putNumber(out, total);
    for (auto& b : blocks) {
        Bytes packed(b.size());
        SIZE_T n = 0;
        if (Compress(h, b.data(), b.size(), packed.data(), packed.size(), &n) && n < b.size()) packed.resize(n);
        else packed = bytes(b);
        putNumber(out, packed.size() + 4); putNumber(out, b.size());
        out.insert(out.end(), packed.begin(), packed.end());
    }
    return out;
}

// A CAB made by makecab.exe, as Microsoft's own are. files: name inside -> content
inline std::wstring makeCab(const std::wstring& dir, const std::vector<std::pair<std::string, std::string>>& files) {
    std::string ddf = ".OPTION EXPLICIT\n.Set Cabinet=on\n.Set Compress=on\n.Set MaxDiskSize=0\n";
    ddf += ".Set DiskDirectory1=\"" + forge::utf8(dir) + "\"\n.Set CabinetNameTemplate=\"t.cab\"\n";
    ddf += ".Set RptFileName=\"" + forge::utf8(dir) + "\\rpt\"\n.Set InfFileName=\"" + forge::utf8(dir) + "\\inf\"\n";
    for (auto& [name, content] : files) {
        putFile(dir + L"\\src\\" + forge::wide(name), content);
        ddf += "\"" + forge::utf8(dir) + "\\src\\" + name + "\" \"" + name + "\"\n";
    }
    putFile(dir + L"\\x.ddf", ddf);
    if (_wsystem((L"makecab.exe /F \"" + dir + L"\\x.ddf\" >nul").c_str())) throw std::runtime_error("makecab failed");
    return dir + L"\\t.cab";
}

using Files = std::map<std::wstring, std::string>;        // path below Windows\WinSxS -> content

inline void ok(int rc) { if (rc) throw std::runtime_error("wimlib: " + forge::utf8(wimlib_get_error_string((wimlib_error_code)rc))); }

// One small image, as Windows setup files have it. extra: path in the image -> a file of the disk, for names Windows cannot store
inline std::wstring makeWim(const std::wstring& dir, const wchar_t* build, const wchar_t* ubr, const Files& files,
                            const std::map<std::wstring, std::wstring>& extra = {}, const wchar_t* edition = L"Professional", const wchar_t* arch = L"9") {
    for (auto& [rel, content] : files) putFile(forge::longPath(dir + L"\\src\\Windows\\WinSxS\\" + rel), content);
    forge::loadWimlib();
    WIMStruct* wim = nullptr;
    ok(wimlib_create_new_wim(WIMLIB_COMPRESSION_TYPE_XPRESS, &wim));
    ok(wimlib_add_image(wim, (dir + L"\\src").c_str(), L"Test", nullptr, WIMLIB_ADD_FLAG_NO_ACLS));
    for (auto& [inside, file] : extra) ok(wimlib_add_tree(wim, 1, file.c_str(), inside.c_str(), WIMLIB_ADD_FLAG_NO_ACLS));
    ok(wimlib_set_image_property(wim, 1, L"WINDOWS/ARCH", arch));
    ok(wimlib_set_image_property(wim, 1, L"WINDOWS/EDITIONID", edition));
    ok(wimlib_set_image_property(wim, 1, L"WINDOWS/VERSION/BUILD", build));
    ok(wimlib_set_image_property(wim, 1, L"WINDOWS/VERSION/SPBUILD", ubr));
    ok(wimlib_write(wim, (dir + L"\\install.wim").c_str(), WIMLIB_ALL_IMAGES, 0, 1));
    wimlib_free(wim);
    return dir + L"\\install.wim";
}

struct Fault {                                            // forge::faultPoint for the length of one test
    static inline std::function<void(const std::wstring&)> at;
    explicit Fault(std::function<void(const std::wstring&)> f) { at = std::move(f); forge::faultPoint = [](const wchar_t* n) { at(n); }; }
    ~Fault() { forge::faultPoint = [](const wchar_t*) {}; }
};

inline std::string message(const std::function<void()>& f) {
    try { f(); } catch (const forge::Error& e) { return e.what(); }
    return "(no Error)";
}
inline bool has(const std::string& text, const char* part) { if (text.find(part) != text.npos) return true; printf("  got: %s\n", text.c_str()); return false; }
