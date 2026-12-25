#include "fakes.h"
#include "cab.h"
#include <windows.h>
#include <algorithm>
#include <string_view>
using namespace forge;
namespace fs = std::filesystem;

static std::string text(const std::wstring& path) { auto b = readFile(path); return {b.begin(), b.end()}; }

TEST(cab_extract) {
    auto dir = freshDir(L"cab_extract");
    auto cab = makeCab(dir, {{"a.txt", "alpha"}, {"sub\\b.txt", "bravo"}});

    auto out = dir + L"\\out";
    auto names = extractCab(cab, out);
    std::sort(names.begin(), names.end());
    CHECK((names == std::vector<std::wstring>{L"a.txt", L"sub\\b.txt"}));
    CHECK(text(out + L"\\a.txt") == "alpha");
    CHECK(text(out + L"\\sub\\b.txt") == "bravo");

    auto some = dir + L"\\some";
    names = extractCab(cab, some, [](const std::wstring& n) { return n == L"a.txt"; });
    CHECK((names == std::vector<std::wstring>{L"a.txt"}));
    CHECK(!fs::exists(longPath(some + L"\\sub")));

    auto deep = dir + L"\\deep";
    for (int i = 0; i < 5; i++) deep += L"\\" + std::wstring(60, L'd');          // 5 * 61 + the folder: well over 260 characters
    CHECK(deep.size() > 300);
    fs::create_directories(longPath(deep));
    extractCab(cab, deep);
    CHECK(text(deep + L"\\sub\\b.txt") == "bravo");
}

TEST(cab_escape) {
    auto dir = freshDir(L"cab_escape");
    auto cab = makeCab(dir, {{"aa\\evil.txt", "evil"}});
    auto bytes = readFile(cab);
    // File names sit uncompressed in the header: a name of the same length can become one that climbs out
    std::string_view from = "aa\\evil.txt", to = "..\\evil.txt";
    auto at = std::search(bytes.begin(), bytes.end(), from.begin(), from.end());
    CHECK(at != bytes.end());
    std::copy(to.begin(), to.end(), at);
    writeFile(dir + L"\\bad.cab", bytes);

    std::string what;
    try { extractCab(dir + L"\\bad.cab", dir + L"\\inner\\out"); } catch (const Error& e) { what = e.what(); }
    CHECK(what.find("outside the target folder") != what.npos);
    CHECK(!fs::exists(longPath(dir + L"\\inner\\evil.txt")));
    CHECK(!fs::exists(longPath(dir + L"\\evil.txt")));
}

TEST(cab_damaged) {
    auto dir = freshDir(L"cab_damaged");
    auto cab = makeCab(dir, {{"a.txt", std::string(5000, 'x')}});
    auto bytes = readFile(cab);
    bytes.resize(bytes.size() - 20);
    writeFile(dir + L"\\cut.cab", bytes);
    putFile(dir + L"\\none.cab", "this is not a cabinet file at all, only text");

    for (auto name : {L"cut.cab", L"none.cab"}) {
        std::string what;
        try { extractCab(dir + L"\\" + name, dir + L"\\out"); } catch (const Error& e) { what = e.what(); }
        CHECK(what.find(utf8(name)) != what.npos);
    }
    CHECK_THROWS(extractCab(dir + L"\\missing.cab", dir + L"\\out"));
}

TEST(cab_split) {
    auto dir = freshDir(L"cab_split");
    std::string noise;
    uint32_t x = 12345;
    for (int i = 0; i < 30000; i++) { x = x * 1664525 + 1013904223; noise += (char)(x >> 24); }       // does not compress, so it must be split
    std::string ddf = ".OPTION EXPLICIT\n.Set Cabinet=on\n.Set Compress=on\n.Set MaxDiskSize=12288\n.Set DiskDirectoryTemplate=\"" + utf8(dir) + "\\d*\"\n"
                      ".Set CabinetNameTemplate=s*.cab\n.Set RptFileName=\"" + utf8(dir) + "\\rpt\"\n.Set InfFileName=\"" + utf8(dir) + "\\inf\"\n"
                      "\"" + utf8(dir) + "\\noise.bin\" \"noise.bin\"\n";
    putFile(dir + L"\\noise.bin", noise);
    putFile(dir + L"\\x.ddf", ddf);
    CHECK(_wsystem((L"makecab.exe /F \"" + dir + L"\\x.ddf\" >nul").c_str()) == 0);
    int parts = 0;                                                            // one folder for each part
    for (auto& e : fs::recursive_directory_iterator(dir)) {
        if (e.path().extension() != L".cab") continue;
        parts++;
        CHECK_THROWS(extractCab(e.path().wstring(), dir + L"\\out" + std::to_wstring(parts)));
    }
    CHECK(parts >= 3);
}
