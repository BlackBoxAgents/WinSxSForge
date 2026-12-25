#include "fakes.h"
#include "iso.h"
#include "loader.h"
#include "wim.h"
#include <windows.h>
#include <wimlib.h>
#include <algorithm>
#include <map>
#include <set>
using namespace forge;
namespace fs = std::filesystem;

static const std::wstring kHash = L"_none_0123456789abcdef";
static std::wstring comp(const std::wstring& name, const std::wstring& version) { return L"amd64_" + name + L"_31bf3856ad364e35_10.0." + version + kHash; }
static std::wstring ntdll(const std::wstring& version) { return comp(L"microsoft-windows-ntdll", version); }

static const Files kSmall{{ntdll(L"26100.100") + L"\\ntdll.dll", "ntdll 100"}, {comp(L"other", L"26100.1") + L"\\sub\\o.dll", "other"}};



TEST(wim_read) {
    auto dir = freshDir(L"wim_read");
    auto file = makeWim(dir, L"26200", L"100", {{L"A\\\u00e9.dll", "12345"}, {L"A\\empty.txt", ""}, {L"Manifests\\m.manifest", "m"}});
    Progress p;
    Wim wim(file, p);
    auto id = wim.guid();
    CHECK(id.size() == 34 && id.starts_with(L"0x") && id.find_first_not_of(L"0123456789abcdef", 2) == id.npos);
    auto images = wim.images();
    CHECK(images.size() == 1 && images[0].index == 1 && images[0].edition == L"Professional" && images[0].arch == L"9" && images[0].build == 26200 && images[0].spBuild == 100);
    std::map<std::wstring, std::pair<bool, uint64_t>> got;
    for (auto& e : wim.list(1, L"\\Windows\\WinSxS")) got[e.path] = {e.directory, e.size};
    CHECK(got.size() == 5);                               // two folders, three files; not WinSxS itself
    CHECK(got[L"\\Windows\\WinSxS\\A"].first && !got[L"\\Windows\\WinSxS\\A\\\u00e9.dll"].first);
    CHECK(got[L"\\Windows\\WinSxS\\A\\\u00e9.dll"].second == 5 && got.contains(L"\\Windows\\WinSxS\\A\\empty.txt") && got[L"\\Windows\\WinSxS\\A\\empty.txt"].second == 0);

    std::wstring deep = dir + L"\\" + std::wstring(120, L'x') + L"\\" + std::wstring(120, L'y');      // over 260 with the file name
    fs::create_directories(longPath(deep));
    wim.extract(1, {L"\\Windows\\WinSxS\\A\\\u00e9.dll"}, deep);
    auto bytes = readFile(deep + L"\\Windows\\WinSxS\\A\\\u00e9.dll");
    CHECK(std::string(bytes.begin(), bytes.end()) == "12345");
    CHECK(!fs::exists(longPath(deep + L"\\Windows\\WinSxS\\Manifests")));

    CHECK(has(message([&] { wim.list(1, L"\\Nowhere"); }), "wimlib dir failed: "));
    CHECK(has(message([&] { wim.extract(1, {L"\\Nowhere"}, dir + L"\\none"); }), "wimlib extract failed: "));
    CHECK(has(message([&] { Wim(dir + L"\\missing.wim", p); }), "wimlib open failed: "));
    p.cancel = true;                                      // libwim itself stops and reports it
    CHECK_THROWS_AS(wim.extract(1, {L"\\Windows\\WinSxS\\A\\\u00e9.dll"}, dir + L"\\cancelled"), Cancelled);
}

TEST(cancel_load) {                                       // Review Focus 3
    auto dir = freshDir(L"cancel_load"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    Progress p;
    RepairSource s(root, p);
    {
        bool staged = false;
        Fault f([&](const std::wstring& at) { if (at == L"extracted") { staged = fs::exists(s.staged() + L"\\" + ntdll(L"26100.100") + L"\\ntdll.dll"); p.cancel = true; } });
        CHECK_THROWS_AS(addImage(wim, wim, s, p), Cancelled);
        CHECK(staged);
    }
    CHECK(s.inventory().empty() && !fs::exists(root + L"\\_staging") && s.history().rows().empty());
    {
        Fault f([&](const std::wstring& at) { if (at == L"write") p.cancel = true; });     // while libwim works
        p.cancel = false;
        CHECK_THROWS_AS(loadFiles({wim, wim}, s, p), Cancelled);                            // not one more failed file: the whole run stops
    }
    CHECK(s.inventory().empty() && !fs::exists(root + L"\\_staging") && s.history().rows().empty());
    p.cancel = false;
    addImage(wim, wim, s, p);
    CHECK(s.inventory().size() == 2 && s.history().rows().size() == 1);
}

TEST(cancel_is_too_late_once_moved) {
    auto dir = freshDir(L"cancel_late"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    Progress p;
    RepairSource s(root, p);
    Fault f([&](const std::wstring& at) { if (at == L"moved") p.cancel = true; });
    CHECK_NOTHROW(addImage(wim, wim, s, p));
    CHECK(s.inventory().size() == 2 && s.history().rows().size() == 1);      // files in, and recorded
}

TEST(disk_full) {                                         // Review Focus 4
    auto dir = freshDir(L"disk_full"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    Progress p;
    RepairSource s(root, p);
    putFile(root + L"\\WinSxS\\" + ntdll(L"26100.50") + L"\\ntdll.dll", "older");
    Fault f([](const std::wstring& at) { if (at == L"write") throw Error("There is not enough space on the disk"); });
    CHECK(has(message([&] { addImage(wim, wim, s, p); }), "There is not enough space on the disk"));
    CHECK(s.inventory().size() == 1 && !fs::exists(root + L"\\_staging") && s.history().rows().empty());
}

// Makes the image claim that this content is 1 PB. Windows images store sizes in a table without a checksum, so libwim believes it.
static void claimHuge(const std::wstring& wim, const std::string& content) {
    putFile(wim + L".part", content);
    std::string hex = sha1File(wim + L".part"), sha;
    for (size_t i = 0; i < hex.size(); i += 2) sha += (char)std::stoi(hex.substr(i, 2), nullptr, 16);
    auto bytes = readFile(wim);
    auto at = std::search(bytes.begin(), bytes.end(), sha.begin(), sha.end(), [](uint8_t a, char b) { return a == (uint8_t)b; });
    if (at == bytes.end()) throw std::runtime_error("content not found in the image");
    // Entry: stored size (7 bytes), flags, offset (8), size (8), part (2), references (4), SHA-1
    for (int back : {30, 14}) for (int i = 0; i < 7; i++) at[i - back] = i == 6 ? 4 : 0;        // 2^50
    writeFile(wim, bytes);
}

TEST(no_space_clears_old_staging) {                      // a killed load can leave 15 GB there, which the next one needs
    auto dir = freshDir(L"no_space"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    claimHuge(wim, "other");
    putFile(root + L"\\_staging\\Windows\\WinSxS\\left\\over.dll", "left over");
    Progress p;
    RepairSource s(root, p);
    CHECK(has(message([&] { addImage(wim, wim, s, p); }), "not enough space"));
    CHECK(!fs::exists(root + L"\\_staging") && s.inventory().empty());
}

TEST(interrupted_first_load) {
    auto dir = freshDir(L"interrupted_first");
    auto files = kSmall;
    for (auto name : {L"a1", L"a2", L"a3", L"y1", L"y2", L"y3", L"z1", L"z2", L"z3"}) files[comp(name, L"26100.7") + L"\\x.dll"] = "x";
    for (auto name : {L"a1", L"z1"}) files[L"Manifests\\" + comp(name, L"26100.7") + L".manifest"] = "m";
    auto wim = makeWim(dir, L"26200", L"100", files);
    auto other = makeWim(dir + L"\\other", L"28000", L"500", {{ntdll(L"28000.500") + L"\\ntdll.dll", "x"}});
    Progress p;
    RepairSource whole(dir + L"\\Whole", p), s(dir + L"\\RS", p);
    addImage(wim, wim, whole, p);
    {
        Fault f([](const std::wstring& at) { if (at == L"moving") throw Error("stopped"); });
        CHECK(has(message([&] { addImage(wim, wim, s, p); }), "stopped"));
    }
    auto arrived = s.inventory();
    CHECK(arrived.size() == 1 && arrived.contains(ntdll(L"26100.100") + L"\\ntdll.dll"));      // ntdll first: it tells the family
    CHECK(has(message([&] { addImage(other, other, s, p); }), "different Windows family than 10.0.26100"));
    CHECK(message([&] { addImage(wim, wim, s, p); }) == "(no Error)");
    CHECK(s.inventory() == whole.inventory() && s.history().rows().size() == 1);
}

TEST(step_throws) {                                      // the window's callback must not unwind through libwim
    auto dir = freshDir(L"step_throws"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    Progress p;
    RepairSource s(root, p);
    p.step = [](const std::wstring&, uint64_t, uint64_t) { throw Error("from the window"); };
    DWORD before = 0, after = 0;
    CHECK(message([&] { addImage(wim, wim, s, p); }) == "from the window");
    GetProcessHandleCount(GetCurrentProcess(), &before);
    for (int i = 0; i < 20; i++) message([&] { addImage(wim, wim, s, p); });
    GetProcessHandleCount(GetCurrentProcess(), &after);
    CHECK(after < before + 10);                          // libwim got to clean up: unwinding through it leaves its files open
    CHECK(s.inventory().empty() && !fs::exists(root + L"\\_staging"));
    p.step = nullptr;
    CHECK(message([&] { addImage(wim, wim, s, p); }) == "(no Error)");
    CHECK(s.inventory().size() == 2);
}

TEST(disk_full_text) {
    auto dir = freshDir(L"disk_full_text");
    auto drive = "The disk " + utf8(dir.substr(0, 3)) + " is full (";
    CHECK(diskFullText(dir, ERROR_SUCCESS).empty() && diskFullText(dir, ERROR_ACCESS_DENIED).empty());      // this PC's disk has room
    CHECK(has(diskFullText(dir, ERROR_DISK_FULL), drive.c_str()) && has(diskFullText(dir, ERROR_HANDLE_DISK_FULL), " MB free)."));
    CHECK(has(diskFullText(dir, ERROR_SUCCESS, UINT64_MAX), drive.c_str()));                                // proven by the free space alone
    // Any wimlib error: a damaged image fails with a checksum error, during which Windows reported a full disk
    auto file = makeWim(dir, L"26200", L"100", kSmall);
    auto bytes = readFile(file);
    const std::string content = "ntdll 100";
    auto at = std::search(bytes.begin(), bytes.end(), content.begin(), content.end());
    CHECK(at != bytes.end());
    if (at != bytes.end()) *at = 'X';
    writeFile(file, bytes);
    Progress p;
    Wim wim(file, p);
    auto extract = [&] { wim.extract(1, {L"\\Windows\\WinSxS\\" + ntdll(L"26100.100") + L"\\ntdll.dll"}, dir); };
    SetLastError(ERROR_DISK_FULL);                       // an old error says nothing about this call
    auto plain = message(extract);
    CHECK(has(plain, "wimlib extract failed: The SHA-1") && plain.find("full") == plain.npos);
    p.step = [](const std::wstring&, uint64_t, uint64_t) { SetLastError(ERROR_DISK_FULL); };
    auto full = message(extract);
    CHECK(has(full, "wimlib extract failed: The SHA-1") && has(full, drive.c_str()));
}

TEST(require_space) {
    auto dir = freshDir(L"require_space");
    CHECK_NOTHROW(requireSpace(dir, 1));
    auto m = message([&] { requireSpace(dir, 5000000ull << 30); });
    CHECK(has(m, "not enough space") && has(m, "5000000.0 GB needed") && has(m, "GB free"));
}

TEST(component_list) {
    auto dir = freshDir(L"component_list"), root = dir + L"\\RS";
    auto app = comp(L"app", L"26100.7"), reg = comp(L"regonly", L"26100.8");
    auto files = kSmall;
    files[app + L"\\app.dll"] = "app";
    files[L"Manifests\\" + app + L".manifest"] = "m";
    files[L"Manifests\\" + reg + L".manifest"] = "m";     // no folder
    files[L"Catalogs\\x.cat"] = "c";
    files[L"Backup\\" + comp(L"junk", L"26100.9") + L".manifest"] = "m";
    auto wim = makeWim(dir, L"26200", L"100", files);
    Progress p;
    RepairSource s(root, p);
    addImage(wim, L"D:\\shown.iso", s, p);
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].build == L"26200.100" && rows[0].edition == L"Professional" && rows[0].added == 6 && rows[0].replaced == 0 && rows[0].skipped == 0);
    CHECK(rows[0].source == L"D:\\shown.iso" && rows[0].id == Wim(wim, p).guid() + L"/1");
    auto list = s.history().componentsOf(rows[0]).names;
    CHECK(list.size() == 4);
    CHECK((std::set<std::wstring>(list.begin(), list.end()) == std::set<std::wstring>{app, reg, ntdll(L"26100.100"), comp(L"other", L"26100.1")}));
}

TEST(image_family) {
    auto dir = freshDir(L"image_family");
    Progress p;
    auto load = [&](const wchar_t* name, const wchar_t* build, const Files& files, const wchar_t* root) {
        auto wim = makeWim(dir + L"\\" + name, build, L"500", files);
        RepairSource s(dir + L"\\" + root, p);
        auto looked = message([&] { lookAtImage(wim, s.family(), p); }), added = message([&] { addImage(wim, wim, s, p); });
        CHECK(looked == added);                           // the window refuses an image at once, with the same words
        return added;
    };
    CHECK(load(L"26h1", L"28000", {{ntdll(L"28000.500") + L"\\ntdll.dll", "x"}}, L"RS28") == "(no Error)");       // an empty folder takes the family of its first image
    CHECK(has(load(L"25h2", L"26200", {{ntdll(L"26100.500") + L"\\ntdll.dll", "x"}}, L"RS28"), "This image is from a different Windows family than 10.0.28000. Use a separate repair source folder for it."));
    CHECK(has(load(L"21h2", L"22000", {{ntdll(L"22000.500") + L"\\ntdll.dll", "x"}}, L"Empty"), "not supported"));          // too old
    CHECK(has(load(L"none", L"26200", {{comp(L"other", L"26100.1") + L"\\o.dll", "x"}}, L"Empty"), "cannot be read"));        // cannot tell
    CHECK(has(load(L"both", L"26200", {{ntdll(L"26100.500") + L"\\ntdll.dll", "x"}, {ntdll(L"28000.500") + L"\\ntdll.dll", "x"}}, L"Empty"), "two Windows families"));
    CHECK(!fs::exists(dir + L"\\Empty\\builds.csv") && fs::is_empty(dir + L"\\Empty\\WinSxS"));
}

TEST(image_refusals) {
    auto dir = freshDir(L"image_refusals");
    Progress p;
    RepairSource s(dir + L"\\RS", p);
    auto home = makeWim(dir + L"\\home", L"26200", L"100", kSmall, {}, L"Core");
    CHECK(has(message([&] { addImage(home, home, s, p); }), "No Pro or Enterprise edition in "));
    auto arm = makeWim(dir + L"\\arm", L"26200", L"100", kSmall, {}, L"Enterprise", L"12");
    CHECK(has(message([&] { addImage(arm, arm, s, p); }), "This image is not x64."));
    for (auto& f : {home, arm}) CHECK(message([&] { lookAtImage(f, 0, p); }) == message([&] { addImage(f, f, s, p); }));
    auto good = lookAtImage(makeWim(dir + L"\\good", L"26200", L"100", kSmall), 0, p);
    CHECK(good.family == 26100 && good.images.size() == 1 && good.images[0].build == 26200 && good.images[0].spBuild == 100);
    CHECK(s.inventory().empty());
}

TEST(image_escape) {                                      // Review Focus 2
    auto dir = freshDir(L"image_escape"), root = dir + L"\\RS";
    putFile(dir + L"\\evil.txt", "evil");
    Progress p;
    RepairSource s(root, p);
    auto colon = makeWim(dir + L"\\colon", L"26200", L"100", kSmall, {{L"\\Windows\\WinSxS\\C:evil.dll", dir + L"\\evil.txt"}});
    CHECK(has(message([&] { addImage(colon, colon, s, p); }), "C:evil.dll"));
    CHECK(s.inventory().empty() && !fs::exists(root + L"\\_staging"));
    // libwim drops names like ".." when it reads an image; whoever stops it, nothing may land outside WinSxS
    auto up = makeWim(dir + L"\\up", L"26200", L"100", kSmall, {{L"\\Windows\\WinSxS\\a\\..\\..\\..\\..\\evil.dll", dir + L"\\evil.txt"}});
    try { addImage(up, up, s, p); } catch (const Error&) {}
    for (auto& e : fs::recursive_directory_iterator(dir)) CHECK(e.path().filename() != L"evil.dll");
}

TEST(load_files) {
    auto dir = freshDir(L"load_files");
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    putFile(dir + L"\\a.cab", "not a cab"); putFile(dir + L"\\b.ISO", "not an iso");
    Progress p;
    std::string log;
    p.log = p.warn = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
    RepairSource s(dir + L"\\RS", p);
    auto m = message([&] { loadFiles({dir + L"\\a.cab", dir + L"\\b.ISO", wim}, s, p); });
    CHECK(has(m, "2 of 3 file(s) not loaded:\n  ") && has(m, "a.cab: ") && has(m, "b.ISO: "));
    CHECK(has(log, "Done: 2 added, 0 compressed files replaced by whole ones, 0.00 GB") && has(log, "a.cab not loaded: "));
    CHECK(log.find("Done:") < log.find("a.cab not loaded"));                   // images first, then patches
    CHECK(s.inventory().size() == 2);
    loadFiles({wim}, s, p);
    CHECK(has(log, "Already loaded, skipped"));
}

TEST(load_list_not_saved) {                               // the files are in, but it is not recorded: said so, and loading it again completes it
    auto dir = freshDir(L"load_list_not_saved"), root = dir + L"\\RS";
    auto wim = makeWim(dir, L"26200", L"100", kSmall);
    Progress p;
    auto list = root + L"\\builds\\" + Wim(wim, p).guid() + L"_1.txt";
    fs::create_directories(list);                         // a folder is where the list should be
    RepairSource s(root, p);
    CHECK(has(message([&] { loadFiles({wim}, s, p); }), "This load could not be recorded, so it does not count as loaded. Load it again. "));
    CHECK(s.inventory().size() == 2 && s.history().rows().empty() && s.unlisted == 1);
    fs::remove(list);
    loadFiles({wim}, s, p);
    CHECK(s.history().rows().size() == 1 && s.history().componentsOf(s.history().rows()[0]).exact);
}
