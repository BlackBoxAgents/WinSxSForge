#include "image_fakes.h"
#include "loader.h"
#include "tempstore.h"
#include <windows.h>
#include <set>
using namespace forge;
namespace fs = std::filesystem;

namespace {

std::wstring comp(const std::wstring& name, const std::wstring& version) { return L"amd64_" + name + L"_31bf3856ad364e35_10.0." + version + L"_none_0123456789abcdef"; }
const std::wstring kNtdll = comp(L"microsoft-windows-ntdll", L"26100.100"), kApp = comp(L"app", L"26100.100"), kBare = comp(L"bare", L"26100.100"), kGone = comp(L"gone", L"26100.50");
const std::wstring kMarker = L"\\WinSxSForge.temp";

// Home and Pro of 26H2, and Pro of the first Windows 11, which is not supported
std::wstring windows(const std::wstring& dir, const char* app = "app") {
    return makeImages(dir, {{L"Core", L"Windows 11 Home", L"9", L"26300", L"100"}, {L"Professional", L"Windows 11 Pro", L"9", L"26300", L"100"}, {L"Professional", L"Old", L"9", L"22000", L"100"}},
                      {{kNtdll + L"\\ntdll.dll", "ntdll"}, {L"Manifests\\" + kNtdll + L".manifest", "<assembly><file name=\"ntdll.dll\" /></assembly>"},
                       {kApp + L"\\app.dll", app}, {L"Manifests\\" + kApp + L".manifest", "<assembly><file name=\"app.dll\" /></assembly>"}, {L"Manifests\\" + kBare + L".manifest", "<assembly />"},
                       {L"Manifests\\" + kGone + L".manifest", "<assembly><file name=\"gone.dll\" /></assembly>"}});    // Microsoft's images are made without the files of old versions
}
std::string text(const std::wstring& path) { auto b = readFile(path); return {b.begin(), b.end()}; }
void editMarker(const std::wstring& folder, const std::string& key, const std::string& value) {
    auto t = text(folder + kMarker);
    auto at = t.find("\n" + key + "=");
    if (at == t.npos) throw std::runtime_error("no " + key);
    at += key.size() + 2;
    writeFlushed(folder + kMarker, t.replace(at, t.find('\n', at) - at, value));
}
int64_t daysAgo(int days) { FILETIME t; GetSystemTimeAsFileTime(&t); return (int64_t)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) - days * 864000000000ll; }

struct Stage {
    std::wstring dir, work;
    Progress p;
    std::string log;
    ImageFile image;
    explicit Stage(const wchar_t* name) : dir(freshDir(name)), work(dir + L"\\Work") {
        p.log = [this](const std::wstring& m) { log += utf8(m) + "\n"; };
        image = readImageFile(windows(dir + L"\\image"), p);
    }
    std::unique_ptr<RepairSource> pro(const StageWish& wish = {}) { return stageEdition(work, image, image.editions.at(1), p, wish); }
    std::unique_ptr<RepairSource> home() { return stageEdition(work, image, image.editions.at(0), p); }
    StagePlan plan(const StageWish& wish = {}) { return planStage(work, image, image.editions.at(1), p, wish); }
    void other(const char* app = "another app") { image = readImageFile(windows(dir + L"\\other", app), p); }        // of the same Windows, with another WinSxS
    std::wstring folder() const { return work + L"\\11.26100.x64"; }
    std::wstring second() const { return folder() + L"_26H2_Pro"; }
    TempFolder only() { auto all = tempFolders(work); return all.size() == 1 ? all[0] : TempFolder{}; }
};

}

TEST(temp_stage_one_edition) {
    Stage s(L"ts_stage");
    CHECK(tempFolders(s.work).empty());
    {
        auto source = s.pro();
        CHECK(source->root() == s.folder() && source->inventory().size() == 6 && source->family() == 26100);
        auto rows = source->history().rows();
        CHECK(rows.size() == 1 && rows[0].edition == L"Professional" && rows[0].build == L"26300.100" && rows[0].id.ends_with(L"/2") && rows[0].source == s.image.path);
        CHECK(checkStore(*source, s.p).empty());
    }
    auto t = s.only();
    CHECK(t.path == s.folder() && t.name == L"11.26100.x64" && t.build == L"26300.100" && t.image == s.image.path && t.staged && !t.wimMade && daysOld(t) == 0);
    putFile(s.folder() + L"\\WinSxS\\mark", "x");
    CHECK(s.home()->root() == s.folder() && fs::exists(s.folder() + L"\\WinSxS\\mark") && tempFolders(s.work).size() == 1);         // Home has the same files here
    CHECK(has(message([&] { stageEdition(s.work, s.image, s.image.editions.at(2), s.p); }), "not supported"));
    auto wrong = s.image.editions.at(1);
    wrong.spBuild = 99;                                   // the file was replaced since it was read
    CHECK(has(message([&] { stageEdition(s.work, s.image, wrong, s.p); }), "has changed"));
    auto evil = s.image.editions.at(1);
    evil.id = L"..\\..\\x";
    CHECK(message([&] { stageEdition(s.work, s.image, evil, s.p); }) != "(no Error)" && tempFolders(s.work).size() == 1 && !fs::exists(s.dir + L"\\x"));
}

TEST(temp_old_family_is_refused) {                        // by what is in the image, whatever its build number says
    Stage s(L"ts_family");
    auto wim = makeImages(s.dir + L"\\old", {{L"Professional", L"Windows 11 Pro", L"9", L"26300", L"100"}}, {{comp(L"microsoft-windows-ntdll", L"22000.100") + L"\\ntdll.dll", "x"}});
    auto image = readImageFile(wim, s.p);
    CHECK(has(message([&] { stageEdition(s.work, image, image.editions[0], s.p); }), "not supported"));
    CHECK(!fs::exists(s.work));
}

TEST(temp_stage_again) {
    Stage s(L"ts_again");
    auto mark = [&] { putFile(s.folder() + L"\\WinSxS\\mark", "x"); };
    auto fresh = [&] { return !fs::exists(s.folder() + L"\\WinSxS\\mark"); };
    s.pro();
    mark();
    editMarker(s.folder(), "used", std::to_string(daysAgo(40)));
    CHECK(daysOld(s.only()) == 40);
    s.pro();
    CHECK(!fresh() && daysOld(s.only()) == 0);            // used as it is
    {
        auto source = s.pro();
        source->history().add({L"26100.200", L"KB1", L"", 1, 0, 0, L"0", L"D:\\kb1.msu", L"ABC"}, {kApp});
    }
    s.pro();
    CHECK(!fresh() && History(s.folder()).rows().size() == 2);                 // with the update that is in it
    { auto plan = s.plan(); CHECK(plan.reuse && plan.place == s.folder() && plan.updates.size() == 1 && plan.updates[0].edition == L"KB1" && plan.updates[0].source == L"D:\\kb1.msu"); }
    { auto plan = s.plan({s.folder()}); CHECK(!plan.reuse && plan.place == s.folder() && plan.updates.empty()); }
    CHECK(s.pro({s.folder()})->root() == s.folder() && fresh() && History(s.folder()).rows().size() == 1);      // the update was taken off the list
    mark();
    editMarker(s.folder(), "staged", "0");                // the program was killed while it loaded
    CHECK(!s.only().staged);
    s.pro();
    CHECK(fresh() && s.only().staged);
    mark();
    fs::create_directories(s.folder() + L"\\_staging");   // the program was killed while it unpacked an update: nothing was moved
    s.pro();
    CHECK(!fresh() && !fs::exists(s.folder() + L"\\_staging"));
    putFile(s.folder() + L"\\_staging\\held", "x");
    {
        HANDLE h = CreateFileW((s.folder() + L"\\_staging\\held").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        s.pro();                                          // it cannot be deleted now
        CloseHandle(h);
        CHECK(!fresh());
    }
    auto marker = text(s.folder() + kMarker);             // up to 0.04 the marker did not say when an update was going in
    const auto at = marker.find("store=");
    writeFlushed(s.folder() + kMarker, marker.erase(at, marker.find('\n', at) + 1 - at));
    fs::create_directories(s.folder() + L"\\_staging");
    s.pro();
    CHECK(fresh());
    mark();
    s.other("app");                                       // the same WinSxS in another file
    s.pro();
    CHECK(!fresh() && s.only().image == s.image.path);
}

TEST(temp_another_store_gets_a_folder_of_its_own) {
    Stage s(L"ts_second");
    s.pro();
    putFile(s.folder() + L"\\WinSxS\\mark", "x");
    const auto first = s.image;
    s.other();
    CHECK(s.plan().place == s.second() && !s.plan().reuse && s.plan().goes == 0);
    CHECK(s.pro()->root() == s.second() && text(s.second() + L"\\WinSxS\\" + kApp + L"\\app.dll") == "another app");
    CHECK(fs::exists(s.folder() + L"\\WinSxS\\mark") && tempFolders(s.work).size() == 2);
    CHECK(s.plan().reuse && s.plan().place == s.second());
    CHECK(s.pro({s.folder()})->root() == s.second() && fs::exists(s.folder() + L"\\WinSxS\\mark"));             // that one holds another WinSxS by now: never replaced
    const auto other = s.image;
    s.image = readImageFile(windows(s.dir + L"\\third", "one more"), s.p);
    CHECK(s.plan().place == s.second() + L"_2");
    CHECK(s.plan({L"", s.folder()}).place == s.folder() && s.plan({L"", s.folder()}).goes == 0);                     // the user deletes that one first
    s.image = first;
    CHECK(s.plan().place == s.folder() && s.plan().reuse && !s.plan({L"", s.folder()}).reuse);
    s.image = other;
    editMarker(s.folder(), "staged", "0");                // left half made: its name can be used again
    dropTemp(s.work, s.second(), s.p);
    CHECK(s.plan().place == s.folder());
    {
        RepairSource busy(s.folder(), s.p);               // another window makes it just now
        CHECK(s.plan().place == s.second());
    }
    CHECK(s.pro()->root() == s.folder() && tempFolders(s.work).size() == 1);
}

TEST(temp_folder_from_before_0_05) {                      // it has another name, and does not say which WinSxS it holds
    Stage s(L"ts_04");
    s.pro();
    const auto old = s.work + L"\\WinSxS_26H2_Pro";
    fs::rename(s.folder(), old);
    auto marker = text(old + kMarker);
    const auto at = marker.find("store=");
    CHECK(at != marker.npos && marker.find('\n', at) - at == 6 + 64);
    if (at == marker.npos) return;
    writeFlushed(old + kMarker, marker.erase(at, marker.find('\n', at) + 1 - at));
    CHECK(!s.plan().reuse || s.plan().place == old);
    CHECK(s.pro()->root() == old && !fs::exists(s.folder()) && text(old + kMarker).find("store=") != std::string::npos);     // it knows from now on
    CHECK(s.home()->root() == old);
}

TEST(temp_what_an_image_has_lost) {                       // counted before it is loaded
    Files files{{kNtdll + L"\\ntdll.dll", "x"}};
    auto put = [&](int from, int to, const wchar_t* version, const wchar_t* file) { for (int i = from; i < to; i++) files[comp(L"c" + std::to_wstring(i), version) + L"\\" + file] = "x"; };
    put(0, 100, L"26100.100", L"a.dll");
    put(0, 60, L"26100.1", L"a.dll");                     // the original is there
    put(60, 74, L"26100.100", L"r\\a.dll");                // or a way back to it
    put(100, 150, L"26100.1", L"a.dll");                  // never updated
    Stage s(L"ts_lost");
    auto look = [&](const wchar_t* name) {
        auto image = readImageFile(makeImages(s.dir + L"\\" + name, {{L"Professional", L"Windows 11 Pro", L"9", L"26100", L"100"}}, files), s.p);
        return planStage(s.work, image, image.editions[0], s.p).originals;
    };
    auto o = look(L"a");
    CHECK(o.updated == 101 && o.lost == 27 && fewOriginals(o));                // ntdll is one of them
    CHECK(!fewOriginals({99, 99}) && !fewOriginals({100, 24}) && fewOriginals({100, 25}) && !fewOriginals({}));
    CHECK(!fs::exists(s.work));                           // only a look
}

TEST(temp_first_release_can_be_loaded) {                  // 26100.1
    Stage s(L"ts_rtm");
    auto image = readImageFile(makeImages(s.dir + L"\\rtm", {{L"Professional", L"Windows 11 Pro", L"9", L"26100", L"1"}}, {{kNtdll + L"\\ntdll.dll", "x"}}), s.p);
    CHECK(withoutUpdates(image.editions[0]) && stageEdition(s.work, image, image.editions[0], s.p)->history().rows().at(0).build == L"26100.1");
}

TEST(temp_stage_beside_what_is_not_ours) {
    Stage s(L"ts_foreign");
    putFile(s.folder() + L"\\mine.txt", "mine");
    CHECK(s.pro()->root() == s.second() && text(s.folder() + L"\\mine.txt") == "mine");         // the name is taken
    fs::remove_all(s.folder());
    dropTemp(s.work, s.second(), s.p);
    putFile(s.dir + L"\\elsewhere\\mine.txt", "mine");
    CHECK(_wsystem((L"mklink /J \"" + s.folder() + L"\" \"" + s.dir + L"\\elsewhere\" >nul").c_str()) == 0);
    CHECK(s.pro()->root() == s.second() && fs::exists(s.dir + L"\\elsewhere\\mine.txt"));
    dropTemp(s.work, s.second(), s.p);
    fs::remove(s.folder());
    fs::create_directories(s.folder());                   // empty: nothing is lost
    CHECK(s.pro()->root() == s.folder());
}

TEST(temp_cancel_leaves_nothing_staged) {
    for (auto point : {L"temp-marked", L"write", L"extracted"}) {
        Stage s(L"ts_cancel");
        Fault f([&](const std::wstring& at) { if (at == point) s.p.cancel = true; });
        bool deleting = false;                            // the window shows that too
        s.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { deleting |= what == L"Deleting"; };
        CHECK_THROWS_AS(s.pro(), Cancelled);
        CHECK(tempFolders(s.work).empty() && !fs::exists(s.folder()) && (deleting || point != std::wstring(L"extracted")));
        s.p.cancel = false;
    }
    Stage s(L"ts_cancel_moved");                          // the files are in, but the rest failed
    { Fault f([](const std::wstring& at) { if (at == L"moved") throw Error("stop"); }); CHECK(has(message([&] { s.pro(); }), "stop")); }
    CHECK(!fs::exists(s.folder()));
    s.p.cancel = true;
    CHECK_THROWS_AS(s.pro(), Cancelled);
    CHECK(!fs::exists(s.folder()));
}

TEST(temp_drop_does_not_follow_links) {                   // nor does the clean-up after Cancel
    for (bool whole : {true, false}) {
        Stage s(L"ts_link");
        auto source = s.pro();
        putFile(s.dir + L"\\mine\\WinSxS\\precious\\a.txt", "mine");
        fs::create_directories(s.folder() + L"\\_staging");
        CHECK(_wsystem((L"mklink /J \"" + s.folder() + L"\\_staging\\Windows\" \"" + s.dir + L"\\mine\" >nul").c_str()) == 0);
        s.p.step = [](const std::wstring&, uint64_t, uint64_t) {};
        if (whole) source.reset(), dropTemp(s.work, s.folder(), s.p);
        else { source->dropStaging(&s.p); CHECK(!fs::exists(s.folder() + L"\\_staging")); }
        CHECK(fs::exists(s.dir + L"\\mine\\WinSxS\\precious\\a.txt"));
    }
}
TEST(temp_drop_has_one_bar) {                             // for all of the folder, that never goes back
    Stage s(L"ts_bar");
    s.pro();
    std::vector<double> parts;
    s.p.step = [&](const std::wstring&, uint64_t done, uint64_t total) { parts.push_back((double)done / total); };
    dropTemp(s.work, s.folder(), s.p);
    CHECK(parts.size() > 2 && parts[0] < 0.9 && parts.back() == 1 && std::ranges::is_sorted(parts));
}

TEST(temp_drop_only_ours) {                               // Review Focus 3
    Stage s(L"ts_drop");
    s.pro();
    auto kept = [&](const std::wstring& path, const std::wstring& file) { return message([&] { dropTemp(s.work, path, s.p); }) != "(no Error)" && fs::exists(file); };
    putFile(s.work + L"\\mine\\file", "x");
    CHECK(kept(s.work + L"\\mine", s.work + L"\\mine\\file") && kept(s.work + L"\\missing", s.work));
    putFile(s.work + L"\\wrong" + kMarker, "something else");
    CHECK(kept(s.work + L"\\wrong", s.work + L"\\wrong" + kMarker) && tempFolders(s.work).size() == 1);
    // Marked, but not directly in the work folder
    auto marker = text(s.folder() + kMarker);
    for (auto dir : {s.dir + L"\\outside", s.work + L"\\mine\\deep", s.work}) {
        putFile(dir + kMarker, marker);
        CHECK(kept(dir, dir + kMarker));
    }
    CHECK(kept(s.work + L"\\..\\outside", s.dir + L"\\outside" + kMarker) && kept(s.work + L"\\11.26100.x64\\..\\..\\outside", s.dir + L"\\outside" + kMarker) && kept(L"", s.work));
    // A link in the work folder to a marked one
    CHECK(_wsystem((L"mklink /J \"" + s.work + L"\\link\" \"" + s.dir + L"\\outside\" >nul").c_str()) == 0);
    CHECK(kept(s.work + L"\\link", s.dir + L"\\outside" + kMarker) && tempFolders(s.work).size() == 1);
    fs::remove(s.work + L"\\link");
    // A link inside one of ours goes, not what is behind it
    CHECK(_wsystem((L"mklink /J \"" + s.folder() + L"\\WinSxS\\link\" \"" + s.dir + L"\\outside\" >nul").c_str()) == 0);
    {
        RepairSource inUse(s.folder(), s.p);
        CHECK(has(message([&] { dropTemp(s.work, s.folder(), s.p); }), "in use") && has(message([&] { s.pro(); }), "in use") && inUse.inventory().size() >= 6 && s.only().staged);
    }
    dropTemp(s.work + L"\\", s.folder() + L"\\", s.p);
    CHECK(!fs::exists(s.folder()) && fs::exists(s.dir + L"\\outside" + kMarker) && fs::exists(s.work + L"\\mine\\file"));
}

TEST(temp_drop_that_is_stopped) {
    Stage s(L"ts_drop_stop");
    s.pro();
    {
        Fault f([&](const std::wstring& at) { if (at == L"temp-deleting") s.p.cancel = true; });
        CHECK_THROWS_AS(dropTemp(s.work, s.folder(), s.p), Cancelled);
    }
    s.p.cancel = false;
    CHECK(s.only().path == s.folder() && !s.only().staged);                    // not whole any more, and still known as ours
    dropTemp(s.work, s.folder(), s.p);
    CHECK(tempFolders(s.work).empty() && !fs::exists(s.folder()));
}

TEST(temp_old_ones) {
    Stage s(L"ts_old");
    s.pro();
    s.other();
    s.pro();
    auto home = s.second();
    editMarker(home, "used", std::to_string(daysAgo(30)));
    editMarker(s.folder(), "used", std::to_string(daysAgo(29)));
    auto old = [&](int days, const std::wstring& but = L"") { std::set<std::wstring> names; for (auto& t : oldTemps(s.work, days, but)) names.insert(t.name); return names; };
    CHECK((old(30) == std::set<std::wstring>{L"11.26100.x64_26H2_Pro"}) && old(29).size() == 2 && old(31).empty() && old(0).empty());
    CHECK(old(30, L"" + s.work + L"\\11.26100.X64_26h2_pro\\").empty());
    editMarker(home, "used", "nonsense");                 // not known: not old
    CHECK(old(29).size() == 1);
    {
        RepairSource source(s.folder(), s.p);
        markWimMade(source, L"D:\\x.wim");
    }
    CHECK(old(29).empty());
    for (auto& t : tempFolders(s.work)) CHECK(t.wimMade == (t.path == s.folder()));
    RepairSource other(s.dir + L"\\ordinary", s.p);
    markWimMade(other, L"D:\\x.wim");
    CHECK(!fs::exists(other.root() + kMarker));           // an ordinary repair source never gets a marker
}

TEST(temp_list_in_use_is_not_damage) {                    // the folder must not be replaced for that
    Stage s(L"temp_list_in_use");
    s.pro();
    putFile(s.folder() + L"\\mine.txt", "x");
    HANDLE h = CreateFileW((s.folder() + L"\\builds.csv").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(has(message([&] { s.pro(); }), "in use"));
    CloseHandle(h);
    CHECK(fs::exists(s.folder() + L"\\mine.txt"));
}
TEST(temp_list_in_use_of_a_folder_with_a_longer_name) {   // the short name is free, but there must be no second one of the same WinSxS
    Stage s(L"temp_list_in_use2");
    s.pro();
    s.other();
    s.pro();
    dropTemp(s.work, s.folder(), s.p);
    CHECK(s.plan().reuse && s.plan().place == s.second());
    HANDLE h = CreateFileW((s.second() + L"\\builds.csv").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(has(message([&] { s.pro(); }), "in use") && !fs::exists(s.folder()));
    CloseHandle(h);
}
TEST(temp_deleted_first_from_another_work_folder) {       // it was changed in Settings while that one was loaded
    Stage s(L"temp_but_elsewhere");
    s.pro();
    const auto old = s.folder();
    s.work = s.dir + L"\\Work2";
    s.other();
    CHECK(message([&] { s.pro({L"", old}); }) == "(no Error)");
    CHECK(!fs::exists(old) && s.only().path == s.folder());
}
TEST(temp_check_store) {
    Stage s(L"ts_check");
    auto source = s.pro();
    CHECK(checkStore(*source, s.p).empty());              // kBare needs no folder, and kGone had none in the image
    auto late = comp(L"late", L"26100.200");              // came with an update
    source->history().add({L"26100.200", L"KB1", L"", 1, 0, 0, L"0", L"D:\\kb1.msu", L"ABC"}, {late, kGone});
    putFile(source->winsxs() + L"\\Manifests\\" + late + L".manifest", "<assembly><file name=\"late.dll\" /></assembly>");
    auto missing = checkStore(*source, s.p);
    CHECK(missing.size() == 1 && missing[0].find(late) != std::wstring::npos);
    putFile(source->winsxs() + L"\\" + late + L"\\late.dll", "x");
    CHECK(checkStore(*source, s.p).empty());
    fs::remove_all(source->winsxs() + L"\\" + kApp);
    fs::remove(source->winsxs() + L"\\Manifests\\" + kBare + L".manifest");
    auto lines = checkStore(*source, s.p);
    CHECK(lines.size() == 2 && lines[0].find(kApp) != std::wstring::npos && has(utf8(lines[0]), "folder") && lines[1].find(kBare) != std::wstring::npos && has(utf8(lines[1]), "manifest"));
    for (auto& e : fs::directory_iterator(source->root() + L"\\builds")) putFile(e.path().wstring(), "damaged");
    lines = checkStore(*source, s.p);
    CHECK(lines.size() == 4 && has(utf8(lines[2]), "26300.100"));             // and what the list of files knows
    RepairSource other(s.dir + L"\\ordinary", s.p);       // not staged: nobody knows what its image had
    loadFiles({makeImages(s.dir + L"\\one", {{L"Professional", L"Pro", L"9", L"26300", L"100"}}, {{kNtdll + L"\\ntdll.dll", "x"}, {L"Manifests\\" + kNtdll + L".manifest", "<assembly />"}, {L"Manifests\\" + kGone + L".manifest", "<assembly><file name=\"gone.dll\" /></assembly>"}})}, other, s.p);
    CHECK(checkStore(other, s.p).empty());
    s.p.cancel = true;
    CHECK_THROWS_AS(checkStore(*source, s.p), Cancelled);
}

TEST(temp_check_finds_missing_files) {                    // inside a component that is there
    Stage s(L"ts_files");
    auto source = s.pro();
    const auto app = source->winsxs() + L"\\" + kApp + L"\\app.dll", late = source->winsxs() + L"\\" + kApp + L"\\sub\\late.dll";
    auto found = [&] { auto lines = checkStore(*source, s.p); std::string all; for (auto& l : lines) all += utf8(l) + "\n"; return all; };
    CHECK(found().empty());
    fs::remove(app);
    CHECK(has(found(), "app.dll is missing") && has(found(), utf8(kApp).c_str()) && checkStore(*source, s.p).size() == 1);
    putFile(app, "ap");
    CHECK(has(found(), "app.dll has another size") && checkStore(*source, s.p).size() == 1);
    putFile(app, "app");
    CHECK(found().empty());
    // An update goes in, and replaces a file
    markStaged(*source, false);
    putFile(app, "whole now"), putFile(late, "late");
    CHECK(found().empty());                               // not whole: nothing is known
    markStaged(*source, true);
    CHECK(found().empty());
    fs::remove(late), fs::remove(app);
    CHECK(has(found(), "2 files are missing, such as") && checkStore(*source, s.p).size() == 1);
    source.reset();
    source = s.pro();                                     // used again: still known
    CHECK(has(found(), "2 files are missing"));
    markWimMade(*source, L"D:\\x.wim");
    CHECK(has(found(), "2 files are missing"));
    // The list is damaged, or from before: no claim
    const auto list = s.folder() + L"\\WinSxSForge.files";
    const auto was = text(list);
    putFile(list, was.substr(0, was.size() / 2));
    CHECK(found().empty());
    putFile(list, was);
    CHECK(has(found(), "2 files are missing"));
    auto marker = text(s.folder() + kMarker);             // 0.05 does not know the line, and drops it when it adds an update
    const auto at = marker.find("files=");
    CHECK(at != marker.npos);
    if (at == marker.npos) return;
    writeFlushed(s.folder() + kMarker, marker.erase(at, marker.find('\n', at) + 1 - at));
    CHECK(found().empty() && s.only().staged);
    fs::remove(list);
    CHECK(found().empty());
    source.reset();
    source = s.pro();
    CHECK(found().empty() && source->root() == s.folder());
}
TEST(temp_killed_while_the_list_of_files_is_written) {    // the folder does not count as whole then
    Stage s(L"ts_files_killed");
    auto source = s.pro();
    markStaged(*source, false);
    int stops = 0;
    { Fault f([&](const std::wstring& at) { if (at == L"files-listed") stops++, throw Error("stop"); }); CHECK(has(message([&] { markStaged(*source, true); }), "stop")); }
    CHECK(stops == 1 && !s.only().staged && checkStore(*source, s.p).empty());
    source.reset();
    CHECK(!s.plan().reuse && s.pro()->root() == s.folder() && s.only().staged);
}

TEST(temp_list_that_cannot_be_read) {
    Stage s(L"ts_damaged");
    s.pro();
    putFile(s.folder() + L"\\builds.csv", "rub");
    CHECK(s.only().path == s.folder() && !s.only().staged);
    editMarker(s.folder(), "used", std::to_string(daysAgo(40)));
    CHECK(oldTemps(s.work, 30, L"").size() == 1);
    CHECK_NOTHROW(s.pro());                               // fresh over it
    CHECK(s.only().staged && History(s.folder()).rows().size() == 1);
    putFile(s.folder() + L"\\builds.csv", "rub");
    dropTemp(s.work, s.folder(), s.p);
    CHECK(!fs::exists(s.folder()));
}
