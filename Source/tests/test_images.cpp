#include "image_fakes.h"
#include "images.h"
#include <algorithm>
#include <cstring>
#include <random>
#include <set>
using namespace forge;
namespace fs = std::filesystem;

static std::set<std::wstring> namesOf(const std::vector<std::wstring>& paths, const std::wstring& dir) {
    std::set<std::wstring> names;
    for (auto& p : paths) names.insert(p.starts_with(dir + L"\\") ? p.substr(dir.size() + 1) : L"? " + p);
    return names;
}
static const Files kTiny{{L"a\\a.dll", "a"}};

TEST(images_versions_and_names) {
    const std::pair<uint32_t, const wchar_t*> versions[] = {{19045, L"22H2"}, {22631, L"23H2"}, {26100, L"24H2"}, {26200, L"25H2"}, {26300, L"26H2"}, {28000, L"26H1"}, {12345, L""}, {0, L""}};
    for (auto& [build, version] : versions) CHECK(displayVersion(build) == version);
    CHECK(windowsName(19045) == L"Windows 10" && windowsName(22000) == L"Windows 11" && windowsName(26300) == L"Windows 11" && windowsName(9600) == L"Older Windows");
    auto shown = [](const wchar_t* id) { return shortEdition({1, id}); };
    CHECK(shown(L"Professional") == L"Pro" && shown(L"Core") == L"Home" && shown(L"Enterprise") == L"Enterprise" && shown(L"ProfessionalN") == L"ProN" && shown(L"CoreSingleLanguage") == L"HomeSingleLanguage");
}

TEST(images_why_not_loadable) {
    auto why = [](const wchar_t* id, const wchar_t* arch, uint32_t build, uint32_t ubr) { return utf8(whyNotLoadable({1, id, L"", arch, L"", build, ubr})); };
    CHECK(why(L"Professional", L"x64", 26200, 100).empty() && why(L"Core", L"x64", 28000, 100).empty());
    for (uint32_t build : {19041, 19045, 22621, 22631}) CHECK(why(L"Professional", L"x64", build, 100).empty());
    for (uint32_t build : {9600, 18363, 20348, 22000}) CHECK(why(L"Professional", L"x64", build, 100) == "This version of Windows is not supported");
    CHECK(has(why(L"Professional", L"ARM64", 26200, 100), "x64") && has(why(L"ServerStandard", L"x64", 26100, 100), "Server"));
    CHECK(why(L"Professional", L"x64", 26100, 1).empty() && !why(L"Professional", L"x64", 0, 0).empty());     // the window asks first
    CHECK(withoutUpdates({1, L"Core", L"", L"x64", L"", 26100, 1}) && withoutUpdates({1, L"Core", L"", L"x64", L"", 22621, 0}) && !withoutUpdates({1, L"Core", L"", L"x64", L"", 26100, 2}));
}

TEST(images_version_that_the_build_does_not_tell) {      // the images of 23H2 say 22621 in the WIM
    Edition e{1, L"Professional", L"Windows 11 Pro", L"x64", L"en-US", 22621, 2861};
    CHECK(versionOf(e) == L"22H2" && catalogVersionsOf(e) == std::vector<std::wstring>{L"22H2"});
    e.version = L"23H2";
    CHECK(versionOf(e) == L"23H2" && catalogVersionsOf(e) == std::vector<std::wstring>{L"23H2"});
    const Edition ten{1, L"Professional", L"Windows 10 Pro", L"x64", L"en-US", 19041, 508};
    CHECK(versionOf(ten) == L"2004" && catalogVersionsOf(ten).size() == 5);       // all of them have the same updates
    CHECK(updatesFolder(e) == L"11.22621.x64" && updatesFolder(ten) == L"10.19041.x64" && updatesFolder({1, L"Core", L"", L"x64", L"", 26300, 5}) == L"11.26100.x64");
}

TEST(images_under_a_folder) {
    auto dir = freshDir(L"images_under"), other = freshDir(L"images_other");
    auto wim = makeWim(freshDir(L"images_under_src"), L"26200", L"100", kTiny);
    putFile(other + L"\\behind.iso", "x");
    for (auto name : {L"\\a.ISO", L"\\sub\\b.wim", L"\\sub\\deep\\c.esd", L"\\sub\\c.txt", L"\\sub\\broken.swm", L"\\iso"}) putFile(dir + name, "x");
    fs::create_directories(dir + L"\\folder.wim");
    splitWim(wim, dir + L"\\install.swm");
    CHECK(fs::exists(dir + L"\\install2.swm"));
    CHECK(_wsystem((L"mklink /J \"" + dir + L"\\link\" \"" + other + L"\" >nul").c_str()) == 0);
    putFile(longPath(dir + L"\\" + std::wstring(120, L'x') + L"\\" + std::wstring(120, L'y') + L"\\long.wim"), "x");
    Progress p;
    std::wstring warned;
    p.warn = [&](const std::wstring& m) { warned += m; };
    auto found = namesOf(imagesUnder(dir, p), dir);
    CHECK((found == std::set<std::wstring>{L"a.ISO", L"sub\\b.wim", L"sub\\deep\\c.esd", L"sub\\broken.swm", L"install.swm", std::wstring(120, L'x') + L"\\" + std::wstring(120, L'y') + L"\\long.wim"}));
    CHECK(warned.empty());
    CHECK(imagesUnder(dir + L"\\missing", p).empty() && has(utf8(warned), "missing"));
    p.cancel = true;
    CHECK_THROWS_AS(imagesUnder(dir, p), Cancelled);
    fs::remove(dir + L"\\link");
    CHECK(isImageName(L"C:\\x\\A.Swm") && isImageName(L"a.esd") && !isImageName(L"C:\\x.wim\\a") && !isImageName(L"a.wim.tmp"));
}

TEST(images_read_only_windows) {
    auto dir = freshDir(L"images_read");
    auto file = makeImages(dir, {{L"", L"Windows Setup Media", L"9", L"26200", L"100"}, {L"WindowsPE", L"Microsoft Windows PE (x64)", L"9", L"26200", L"100", L"WindowsPE"},
                                 {L"Core", L"Windows 11 Home", L"9", L"26200", L"10251", L"Client"}, {L"Professional", L"Windows 11 Pro", L"12", L"26100", L"7"}});
    Progress p;
    auto f = readImageFile(file, p);
    CHECK(f.path == file && f.inside == L"install.wim" && !f.iso && f.size == fs::file_size(file) && f.written > 130000000000000000);
    CHECK(f.editions.size() == 2);
    auto& home = f.editions.at(0);
    CHECK(home.index == 3 && home.id == L"Core" && home.name == L"Windows 11 Home" && home.arch == L"x64" && home.language == L"en-US" && home.build == 26200 && home.spBuild == 10251);
    CHECK(f.editions.at(1).index == 4 && f.editions.at(1).arch == L"ARM64");

    auto refused = [&](const std::wstring& path, const char* why) {
        bool notWindows = false;
        try { readImageFile(path, p); } catch (const NotWindows& e) { notWindows = has(e.what(), why) && has(e.what(), utf8(fs::path(path).filename().wstring()).c_str()); }
        CHECK(notWindows);
    };
    refused(makeImages(dir + L"\\pe", {{L"WindowsPE", L"Microsoft Windows PE (x64)", L"9", L"26200", L"100", L"WindowsPE"}}), "no Windows edition");
    putFile(dir + L"\\store\\a.dll", "a");
    captureWim(dir + L"\\ours.wim", dir + L"\\store", L"\\Windows\\WinSxS", kRepairImage, L"", p);
    refused(dir + L"\\ours.wim", "made by this program");
    putFile(dir + L"\\bad.wim", "not a WIM at all");
    CHECK_THROWS(readImageFile(dir + L"\\bad.wim", p));
    CHECK_THROWS(readImageFile(dir + L"\\missing.wim", p));
}

TEST(images_split) {
    auto dir = freshDir(L"images_split");
    std::mt19937 random(1);
    Files files;
    for (int i = 0; i < 6; i++) { std::string data(60000, 0); for (auto& c : data) c = (char)random(); files[L"f" + std::to_wstring(i) + L".bin"] = data; }
    auto first = dir + L"\\parts\\my.install.swm";
    fs::create_directories(dir + L"\\parts");
    splitWim(makeWim(dir, L"26200", L"100", files), first);
    Progress p;
    auto f = readImageFile(first, p);
    uint64_t total = 0; int parts = 0;
    for (auto& e : fs::directory_iterator(dir + L"\\parts")) total += e.file_size(), parts++;
    CHECK(parts >= 3 && f.size == total && f.inside == L"my.install.swm (" + std::to_wstring(parts) + L" parts)");
    { OpenImage open(first, p); open.wim().extract(1, {L"\\Windows\\WinSxS"}, dir + L"\\out"); }
    for (auto& [name, data] : files) CHECK(readFile(dir + L"\\out\\Windows\\WinSxS\\" + name) == bytes(data));
    CHECK(has(message([&] { readImageFile(dir + L"\\parts\\my.install2.swm", p); }), "part 2"));
    fs::remove(dir + L"\\parts\\my.install3.swm");
    CHECK(has(message([&] { readImageFile(first, p); }), "my.install3.swm"));
}

TEST(images_in_an_iso) {
    auto dir = freshDir(L"images_iso");
    Files files;
    std::mt19937 random(1);
    for (int i = 0; i < 4; i++) { std::string data(60000, 0); for (auto& c : data) c = (char)random(); files[L"f" + std::to_wstring(i) + L".bin"] = data; }
    auto wim = makeWim(dir + L"\\w", L"26300", L"100", files);
    fs::create_directories(dir + L"\\split\\sources"); fs::create_directories(dir + L"\\whole\\sources");
    fs::copy_file(wim, dir + L"\\whole\\sources\\install.wim");
    splitWim(wim, dir + L"\\split\\sources\\install.swm");
    Progress p;
    auto whole = makeIso(dir + L"\\whole", dir + L"\\whole.iso");
    auto f = readImageFile(whole, p);
    CHECK(f.iso && f.inside == L"install.wim" && f.size == fs::file_size(whole) && f.editions.size() == 1 && f.editions[0].build == 26300);
    auto split = makeIso(dir + L"\\split", dir + L"\\split.iso");
    CHECK(readImageFile(split, p).inside.starts_with(L"install.swm ("));
    {
        OpenImage open(split, p);                         // the ISO stays mounted as long as this
        open.wim().extract(1, {L"\\Windows\\WinSxS"}, dir + L"\\out");
    }
    for (auto& [name, data] : files) CHECK(readFile(dir + L"\\out\\Windows\\WinSxS\\" + name) == bytes(data));
    CHECK(fs::remove(split) && fs::remove(whole));        // nothing keeps them open

    auto notWindows = [&](const wchar_t* name, const wchar_t* inside, const char* why) {
        putFile(dir + L"\\" + name + inside, "x");
        auto iso = makeIso(dir + L"\\" + name, dir + L"\\" + name + L".iso");
        CHECK_THROWS_AS(readImageFile(iso, p), NotWindows);
        CHECK(has(message([&] { readImageFile(iso, p); }), (utf8(name) + ".iso").c_str()) && has(message([&] { readImageFile(iso, p); }), why));
    };
    notWindows(L"linux", L"\\casper\\vmlinuz", "Linux");
    notWindows(L"setup", L"\\sources\\boot.wim", "setup or recovery");
    notWindows(L"music", L"\\song.mp3", "no Windows");
}
