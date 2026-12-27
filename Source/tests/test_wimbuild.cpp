#include "jobs_fakes.h"
#include "wimbuild.h"
#include <set>
#include <winioctl.h>

namespace {

struct WimJob : Job {                                     // a small source with all that a real one has
    explicit WimJob(const wchar_t* name) : Job(name, {image2000()}) {
        putFile(root + L"\\WinSxS\\Catalogs\\\u00e9\u4fee.cat", "catalog");
        putFile(root + L"\\WinSxS\\" + comp(L"a", 2000) + L"\\sub\\deep\\empty.txt", "");
        putFile(root + L"\\WinSxS\\" + comp(L"b", 2000) + L"\\twin.dll", "2000");       // the same content as another file
        fs::create_directories(root + L"\\WinSxS\\" + comp(L"nofiles", 2000));
    }
    std::wstring wim() const { return root + L"\\WinSxS.wim"; }
    std::wstring temp() const { return wim() + L".tmp"; }
    WimWay make(WimWay way = WimWay::Full) { RepairSource s(root, p); auto how = buildRepairWim(s, p, way); CHECK(placeRepairWim(s)); return how; }
    WimState state() const { return repairWimOf(root).state; }
};

}

// What comes out of the WIM is what is in the folder: each file by content, and each folder
static void checkSame(WimJob& j, const wchar_t* outName) {
    auto files = filesUnder(j.root + L"\\WinSxS");
    auto folders = [](const std::wstring& base) {
        std::set<std::wstring> all;
        for (auto& e : fs::recursive_directory_iterator(base)) if (e.is_directory()) all.insert(e.path().wstring().substr(base.size()));
        return all;
    };
    auto out = freshDir(outName);
    { Wim wim(j.wim(), j.p); wim.extract(1, {L"\\Windows\\WinSxS"}, out); }
    auto inside = out + L"\\Windows\\WinSxS";
    CHECK(filesUnder(inside) == files && folders(inside) == folders(j.root + L"\\WinSxS"));
    for (auto& f : files) CHECK(sha256File(inside + L"\\" + f.first) == sha256File(j.root + L"\\WinSxS\\" + f.first));
}

TEST(wim_build_holds_exactly_the_source) {
    WimJob j(L"wb_same");
    auto before = filesUnder(j.root + L"\\WinSxS");
    CHECK(j.state() == WimState::None);
    CHECK(j.make() == WimWay::Full);
    CHECK(there(j.wim()) && !there(j.temp()));
    CHECK(filesUnder(j.root + L"\\WinSxS") == before);
    Wim wim(j.wim(), j.p);
    auto out = freshDir(L"wb_same_out");
    wim.extract(1, {L"\\Windows\\WinSxS"}, out);
    auto back = filesUnder(out);
    CHECK(back.size() == before.size() && before.size() >= 7);
    for (auto& [name, size] : before) {
        auto copy = out + L"\\Windows\\WinSxS\\" + name;
        CHECK(there(copy) && sha256File(copy) == sha256File(j.root + L"\\WinSxS\\" + name));
    }
    CHECK(there(out + L"\\Windows\\WinSxS\\" + comp(L"nofiles", 2000)));
    std::set<std::wstring> top;                           // nothing else in the image
    for (auto& e : wim.list(1, L"\\")) if (!e.path.starts_with(L"\\Windows\\WinSxS")) top.insert(e.path);
    CHECK(top == std::set<std::wstring>{L"\\Windows"});
    CHECK(wim.name(1) == L"WinSxSForge repair source" && has(wim.description(1), "Builds: 26200.2000"));
}

TEST(wim_update_holds_exactly_the_source) {
    WimJob j(L"wu_same");
    auto in = j.root + L"\\WinSxS\\";
    putFile(in + L"Manifests\\becomes a folder", "file");
    putFile(in + comp(L"c", 2000) + L"\\becomes a file\\x.dll", "x");
    putFile(in + comp(L"c", 2000) + L"\\same size.dll", "one");
    j.make();
    { RepairSource s(j.root, j.p); loadFiles({patch(), image3000()}, s, j.p); }
    fs::remove_all(in + comp(L"b", 2000));                // its twin.dll has the same content as a file that stays
    fs::remove(in + comp(L"nofiles", 2000));
    fs::create_directories(in + comp(L"empty and new", 3000) + L"\\sub");
    fs::remove(in + L"Manifests\\becomes a folder");
    putFile(in + L"Manifests\\becomes a folder\\\u4fee.manifest", "new");
    fs::remove_all(in + comp(L"c", 2000) + L"\\becomes a file");
    putFile(in + comp(L"c", 2000) + L"\\becomes a file", "y");
    putFile(in + comp(L"c", 2000) + L"\\same size.dll", "two");
    CHECK(j.state() == WimState::Old);
    CHECK(j.make(WimWay::Update) == WimWay::Update);
    CHECK(j.state() == WimState::UpToDate && !there(j.temp()));
    checkSame(j, L"wu_same_out");
    auto size = fs::file_size(j.wim());
    { Wim wim(j.wim(), j.p); CHECK(wim.name(1) == L"WinSxSForge repair source" && has(wim.description(1), "26200.3000")); }
    CHECK(j.make(WimWay::Update) == WimWay::Update && j.state() == WimState::UpToDate);          // nothing has changed
    CHECK(j.make() == WimWay::Full);
    CHECK(size <= fs::file_size(j.wim()) + 2000);         // what is gone takes no room
}

TEST(wim_update_does_not_read_what_is_the_same) {
    WimJob j(L"wu_reads");
    j.make();
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    HANDLE h = CreateFileW((j.root + L"\\WinSxS\\" + comp(L"b", 2000) + L"\\twin.dll").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(message([&] { CHECK(j.make(WimWay::Update) == WimWay::Update); }) == "(no Error)");
    CHECK(message([&] { j.make(); }) != "(no Error)");    // a full one has to
    CloseHandle(h);
    checkSame(j, L"wu_reads_out");
}

// A power cut damages files at their full size, and an image brings them back with their own old dates: name, size and date tell nothing then
TEST(wim_update_takes_nothing_that_was_written_again) {
    WimJob j(L"wu_again");
    auto file = j.root + L"\\WinSxS\\" + comp(L"b", 2000) + L"\\twin.dll";
    auto good = readFile(file), bad = good;
    bad[0] ^= 0xFF;
    auto date = fs::last_write_time(file);
    writeFile(file, bad);
    fs::last_write_time(file, date);
    j.make();
    writeFile(file, good);
    fs::last_write_time(file, date);
    CHECK(j.state() == WimState::Old);
    CHECK(j.make(WimWay::Update) == WimWay::Update && j.state() == WimState::UpToDate);
    checkSame(j, L"wu_again_out");
}

TEST(wim_update_only_of_the_same_folder) {
    WimJob j(L"wu_other");
    auto in = j.root + L"\\WinSxS", old = j.root + L"\\WinSxS_old", name = L"\\" + comp(L"b", 2000) + L"\\twin.dll";
    fs::copy(in, old, fs::copy_options::recursive);       // the old source, from before the WIM, with other content in one file
    auto data = readFile(in + name);
    data[0] ^= 0xFF;
    writeFile(old + name, data);
    for (auto& e : fs::recursive_directory_iterator(in)) if (e.is_regular_file()) fs::last_write_time(old + e.path().wstring().substr(in.size()), e.last_write_time());
    Sleep(30);
    j.make();
    fs::rename(in, j.root + L"\\away");
    fs::rename(old, in);                                  // back to the old source
    CHECK(j.state() == WimState::Old);
    CHECK(j.make(WimWay::Update) == WimWay::Full && has(j.log, "Updating WinSxS.wim did not work"));
    checkSame(j, L"wu_other_out");
}

TEST(wim_update_a_changed_source) {
    WimJob j(L"wu_changed");
    j.make();
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    {
        int n = 0;
        Fault f([&](const std::wstring& at) { if (at == L"wim-written" && !n++) putFile(j.root + L"\\WinSxS\\new\\late.dll", "late"); });
        CHECK(j.make(WimWay::Update) == WimWay::Full);
    }
    CHECK(j.state() == WimState::UpToDate);               // the full one tells of the source as it was when it began
    checkSame(j, L"wu_changed_out");
}

TEST(wim_build_links_and_deep_folders) {
    WimJob j(L"wb_deep");
    auto deep = j.root + L"\\WinSxS\\" + comp(L"a", 2000);
    for (int i = 0; i < 60; i++) deep += L"\\d";
    putFile(longPath(deep + L"\\x.dll"), "deep");
    // A junction to a folder above it: it is one thing, not all that is behind it
    CHECK(_wsystem((L"mklink /J \"" + j.root + L"\\WinSxS\\" + comp(L"b", 2000) + L"\\up\" \"" + j.root + L"\\WinSxS\" >nul").c_str()) == 0);
    CHECK(j.make() == WimWay::Full && j.state() == WimState::UpToDate);
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    CHECK(j.make(WimWay::Update) == WimWay::Update && j.state() == WimState::UpToDate);
    fs::remove(j.root + L"\\WinSxS\\" + comp(L"b", 2000) + L"\\up");      // only the link
}

TEST(wim_update_space) {
    const uint64_t gb = 1ull << 30;
    CHECK(wimUpdateSpaceFor(40 * gb, 5 * gb, 100 * gb) >= 42 * gb && wimUpdateSpaceFor(40 * gb, 5 * gb, 100 * gb) <= 45 * gb);
    CHECK(wimUpdateSpaceFor(40 * gb, 0, 43 * gb) == wimSpaceFor(43 * gb));     // after a clean-up: no more than a full one
}

TEST(wim_update_makes_it_completely_if_it_must) {
    WimJob j(L"wu_full");
    CHECK(j.make(WimWay::Update) == WimWay::Full && has(j.log, "There is no WinSxS.wim to update"));
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    auto data = readFile(j.wim());
    for (size_t i = 208; i < 240; i++) data[i] ^= 0x5A;    // the data of a file that has not changed
    writeFile(j.wim(), data);
    CHECK(j.make(WimWay::Update) == WimWay::Full && has(j.log, "Updating WinSxS.wim did not work"));
    CHECK(j.state() == WimState::UpToDate);
    checkSame(j, L"wu_full_out");
}

TEST(wim_update_foreign_cancel_and_in_use) {
    WimJob j(L"wu_stop");
    j.make();
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    auto hash = sha256File(j.wim());
    std::set<std::wstring> steps;
    j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { steps.insert(what); };
    {
        RepairSource s(j.root, j.p);
        Held reader(j.wim());                             // a PC reads the old one
        CHECK(buildRepairWim(s, j.p, WimWay::Update) == WimWay::Update && !placeRepairWim(s));
        dropNewWim(j.root);
    }
    CHECK(steps.size() >= 3 && sha256File(j.wim()) == hash);
    for (auto& at : steps) {
        j.p.cancel = false;
        j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == at) j.p.cancel = true; };
        RepairSource s(j.root, j.p);
        CHECK_THROWS_AS(buildRepairWim(s, j.p, WimWay::Update), Cancelled);
        CHECK(!there(j.temp()) && sha256File(j.wim()) == hash);
    }
    j.p.cancel = false;
    j.p.step = {};
    fs::remove(j.wim());
    fs::copy_file(image3000(), j.wim());
    RepairSource s(j.root, j.p);
    CHECK(has(message([&] { buildRepairWim(s, j.p, WimWay::Update); }), "Move it somewhere else first"));
}

TEST(wim_build_up_to_date_rule) {
    WimJob j(L"wb_state");
    j.make();
    auto w = repairWimOf(j.root);
    CHECK(w.state == WimState::UpToDate && w.made.size() == 16 && w.made.starts_with(L"20"));
    { RepairSource s(j.root, j.p); }                      // opening it changes nothing
    CHECK(j.state() == WimState::UpToDate);
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    CHECK(j.state() == WimState::Old);
    j.make();
    CHECK(j.state() == WimState::UpToDate);
    fs::remove_all(j.root + L"\\WinSxS\\" + comp(L"b", 2000));                 // as a clean-up that keeps all rows, or a load that was stopped
    CHECK(j.state() == WimState::Old);
    j.make();
    auto manifest = j.root + L"\\WinSxS\\Manifests\\late.manifest", dll = j.root + L"\\WinSxS\\" + comp(L"a", 2000) + L"\\a.dll";
    putFile(manifest, "from a load that was killed");      // no row, and no new name in WinSxS itself
    CHECK(j.state() == WimState::Old);
    fs::remove(manifest);
    CHECK(j.state() == WimState::UpToDate);
    putFile(dll, "a whole file for a compressed one");
    CHECK(j.state() == WimState::Old);
}

TEST(wim_build_foreign_file_is_never_replaced) {
    WimJob j(L"wb_foreign");
    fs::copy_file(image3000(), j.wim());
    auto hash = sha256File(j.wim());
    CHECK(j.state() == WimState::Unknown);
    {
        RepairSource s(j.root, j.p);
        CHECK(has(message([&] { buildRepairWim(s, j.p); }), "Move it somewhere else first"));
    }
    CHECK(sha256File(j.wim()) == hash && !there(j.temp()));
    putFile(j.wim(), "rubbish");
    CHECK(j.state() == WimState::Unknown);
    RepairSource s(j.root, j.p);
    CHECK(has(message([&] { buildRepairWim(s, j.p); }), "Move it somewhere else first"));
}

TEST(wim_build_cancel_leaves_nothing) {
    WimJob j(L"wb_cancel");
    j.make();
    auto hash = sha256File(j.wim());
    std::set<std::wstring> steps;
    j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { steps.insert(what); };
    { RepairSource s(j.root, j.p); buildRepairWim(s, j.p); dropNewWim(j.root); }
    CHECK(steps.size() >= 3 && !there(j.temp()));
    for (auto& at : steps) {                              // stopped in each part of the work
        j.p.cancel = false;
        j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == at) j.p.cancel = true; };
        RepairSource s(j.root, j.p);
        CHECK_THROWS_AS(buildRepairWim(s, j.p), Cancelled);
        CHECK(!there(j.temp()) && sha256File(j.wim()) == hash);
    }
}

TEST(wim_build_old_one_in_use) {
    WimJob j(L"wb_in_use");
    j.make();
    auto hash = sha256File(j.wim());
    RepairSource s(j.root, j.p);
    loadFiles({patch()}, s, j.p);
    buildRepairWim(s, j.p);
    {
        Held reader(j.wim());
        CHECK(!placeRepairWim(s));
        CHECK(sha256File(j.wim()) == hash && there(j.temp()));
    }
    CHECK(placeRepairWim(s) && j.state() == WimState::UpToDate && !there(j.temp()));
}

TEST(wim_build_space) {
    CHECK(wimSpaceFor(100ull << 30) >= 55ull << 30 && wimSpaceFor(100ull << 30) <= 80ull << 30);
    CHECK(wimSpaceFor(0) > 0);
}

TEST(wim_build_too_little_space) {
    WimJob j(L"wb_space");
    auto huge = j.root + L"\\WinSxS\\huge.bin";               // 8 TB that take no room on the disk
    HANDLE h = CreateFileW(huge.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    LARGE_INTEGER size{};
    size.QuadPart = 8ll << 40;
    CHECK(DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr) && SetFilePointerEx(h, size, nullptr, FILE_BEGIN) && SetEndOfFile(h));
    CloseHandle(h);
    j.p.step = [&](const std::wstring&, uint64_t, uint64_t) { j.p.cancel = true; };       // a build without the check stops here, instead of reading all of it
    {
        RepairSource s(j.root, j.p);
        CHECK(has(message([&] { try { buildRepairWim(s, j.p); } catch (const Cancelled&) {} }), "There is not enough space"));
    }
    CHECK(!there(j.temp()));
    fs::remove(huge);
}

TEST(wim_build_foreign_file_that_came_meanwhile) {
    WimJob j(L"wb_foreign_late");
    RepairSource s(j.root, j.p);
    buildRepairWim(s, j.p);
    putFile(j.wim(), "somebody's own");
    CHECK(has(message([&] { placeRepairWim(s); }), "Move it somewhere else first") && fs::file_size(j.wim()) == 14);
}

TEST(wim_build_opening_deletes_what_a_crash_left) {
    WimJob j(L"wb_left");
    putFile(j.temp(), "half a wim");
    { RepairSource s(j.root, j.p); }
    CHECK(!there(j.temp()));
}

TEST(wim_build_refused_while_something_is_unfinished) {
    WimJob j(L"wb_refused");
    RepairSource s(j.root, j.p);
    fs::create_directories(j.root + L"\\_new");
    CHECK(has(message([&] { buildRepairWim(s, j.p); }), "Starting over has not finished"));
    fs::remove(j.root + L"\\_new");
    fs::create_directories(j.root + L"\\_removed");
    CHECK(has(message([&] { buildRepairWim(s, j.p); }), "clean-up"));
    fs::remove(j.root + L"\\_removed");
    s.problem = "a problem";
    CHECK(has(message([&] { buildRepairWim(s, j.p); }), "a problem"));
    CHECK(!there(j.wim()) && !there(j.temp()));
    Job empty(L"wb_empty");
    RepairSource none(empty.root, empty.p);
    CHECK(has(message([&] { buildRepairWim(none, empty.p); }), "There is no repair source"));
}

TEST(wim_build_damage_is_found) {
    WimJob j(L"wb_damage");
    auto hash = [&] { j.make(); return sha256File(j.wim()); }();
    Fault f([&](const std::wstring& at) {
        if (at != L"wim-written") return;
        auto data = readFile(j.temp());
        for (size_t i = 208; i < 240; i++) data[i] ^= 0x5A;                    // just after the header: the first file's data
        writeFile(j.temp(), data);
    });
    RepairSource s(j.root, j.p);
    CHECK(message([&] { buildRepairWim(s, j.p); }) != "(no Error)");
    CHECK(!there(j.temp()) && sha256File(j.wim()) == hash);
}

TEST(wim_build_a_changed_source_is_found) {
    WimJob j(L"wb_changed");
    Fault f([&](const std::wstring& at) { if (at == L"wim-written") putFile(j.root + L"\\WinSxS\\new\\late.dll", "late"); });
    RepairSource s(j.root, j.p);
    CHECK(has(message([&] { buildRepairWim(s, j.p); }), "late.dll"));
    CHECK(!there(j.temp()) && !there(j.wim()));
}

// ---------------------------------------------------------------- The jobs and rules of the window

TEST(wim_job_after_start) {
    Job j(L"wj_start", {image2000()});
    j.o.files = {patch()};
    j.o.wim = true;
    int begun = 0;
    auto r = runStart(j.o, j.p, [](auto&) { return false; }, [&] { begun++; });
    CHECK(r.good && !r.noWim && begun == 1 && r.main == L"Finished" && has(r.more, "WinSxS.wim is made"));
    CHECK(repairWimOf(j.root).state == WimState::UpToDate);
    r = runStart(j.o, j.p, [](auto&) { return false; }, [&] { begun++; });     // nothing new: not made again
    CHECK(r.good && begun == 1 && has(r.more, "up to date already"));
    j.o.wim = false;
    j.o.files = {image3000()};
    CHECK(j.run().good && repairWimOf(j.root).state == WimState::Old);
}

TEST(wim_job_after_start_over_and_clean_up) {
    Job j(L"wj_over", {image2000(), image3000()});
    j.o.wim = true;
    j.o.mode = Mode::KeepBuilds;
    j.o.keep = {3000};
    j.answers = {true};
    auto r = j.run();
    CHECK(r.good && !r.noWim && repairWimOf(j.root).state == WimState::UpToDate);
    j.o.mode = Mode::StartOver;
    j.o.image = image4000();
    r = j.run();
    CHECK(r.good && !r.noWim && r.askDelete && repairWimOf(j.root).state == WimState::UpToDate);
}

TEST(wim_job_failure_leaves_the_start_good) {
    Job j(L"wj_fail", {image2000()});
    putFile(j.root + L"\\WinSxS.wim", "something else");
    j.o.files = {patch()};
    j.o.wim = true;
    auto r = j.run();
    CHECK(r.good && r.noWim && has(r.main, "but WinSxS.wim was not made") && has(r.more, "Move it somewhere else first"));
    CHECK(j.builds().size() == 2);
}

TEST(wim_job_cancelled_in_start) {
    Job j(L"wj_cancel", {image2000()});
    j.o.files = {patch()};
    j.o.wim = true;
    auto r = runStart(j.o, j.p, [](auto&) { return false; }, [&] { j.p.cancel = true; });
    CHECK(r.good && r.noWim && has(r.more, "was stopped") && has(r.more, "still no WinSxS.wim") && j.builds().size() == 2);
}

TEST(wim_job_now_and_in_use) {
    Job j(L"wj_now", {image2000()});
    std::vector<Question> asked;
    bool answer = false;
    std::unique_ptr<Held> reader;
    auto run = [&] { return runWim(j.root, j.p, [&](const Question& q) { asked.push_back(q); if (answer) reader.reset(); return answer; }, WimWay::Full); };
    auto r = run();
    CHECK(r.good && !r.reopen && r.wim && r.wim->state == WimState::UpToDate && asked.empty());
    { RepairSource s(j.root, j.p); loadFiles({patch()}, s, j.p); }
    reader = std::make_unique<Held>(j.root + L"\\WinSxS.wim");
    r = run();
    CHECK(!r.good && asked.size() == 1 && asked[0].retry && has(r.more, "in use") && has(r.more, "older than the source") && r.wim->state == WimState::Old);
    CHECK(!there(j.root + L"\\WinSxS.wim.tmp"));
    answer = true;
    r = run();
    CHECK(r.good && asked.size() == 2 && r.wim->state == WimState::UpToDate);
    CHECK(!runWim(freshDir(L"wj_none"), j.p, [](auto&) { return false; }, WimWay::Full).good && !there(freshDir(L"wj_none") + L"\\WinSxS"));
}

TEST(wim_job_update) {
    Job j(L"wj_update", {image2000()});
    auto no = [](auto&) { return false; };
    auto r = runWim(j.root, j.p, no, WimWay::Update);     // there is none yet: that is no failure to tell of
    CHECK(r.good && has(r.more, "WinSxS.wim is made") && !has(r.more, "did not work"));
    j.o.files = {patch()};
    j.o.wim = true;
    j.o.wimWay = WimWay::Update;
    r = j.run();
    CHECK(r.good && !r.noWim && has(r.more, "WinSxS.wim is updated") && repairWimOf(j.root).state == WimState::UpToDate);
    { RepairSource s(j.root, j.p); loadFiles({image3000()}, s, j.p); }
    r = runWim(j.root, j.p, no, WimWay::Update);
    CHECK(r.good && has(r.more, "WinSxS.wim is updated") && r.wim->state == WimState::UpToDate);
    auto data = readFile(j.root + L"\\WinSxS.wim");
    for (size_t i = 208; i < 240; i++) data[i] ^= 0x5A;
    writeFile(j.root + L"\\WinSxS.wim", data);
    r = runWim(j.root, j.p, no, WimWay::Update);
    CHECK(r.good && has(r.more, "WinSxS.wim is made") && has(r.more, "updating the old one did not work"));
}

TEST(wim_model_texts) {
    Job j(L"wj_model", {image2000()});
    CHECK(runWim(j.root, j.p, [](auto&) { return false; }, WimWay::Full).good);
    Model m;
    afterOpen(m, j.open());
    refresh(m);
    CHECK(viewOf(m).wim && hasWim(m) && has(wimText(m), "up to date"));
    auto after = m;
    Result r;
    r.good = true;                                        // Start changed the source: nothing is known until it was opened again
    afterStart(after, r);
    CHECK(!after.wim && wimText(after).empty());
    after = m;
    r = {};
    r.reopen = false;                                     // nothing was touched
    afterStart(after, r);
    CHECK(after.wim.has_value());
    m.wim->state = WimState::Old;
    CHECK(hasWim(m) && has(wimText(m), "older than the source"));
    m.wim->state = WimState::Unknown;
    CHECK(!hasWim(m) && has(wimText(m), "not from this program"));
    m.wim->state = WimState::None;
    CHECK(!hasWim(m) && wimText(m) == L"not made yet");
    CHECK(!orderOf(m).wim);
    m.wimAfter = true;
    CHECK(orderOf(m).wim && orderOf(m).wimWay == WimWay::Full);          // the recommended one, until the other is chosen
    m.wimWay = WimWay::Update;
    CHECK(orderOf(m).wimWay == WimWay::Update);
    m.problem = L"x";
    CHECK(!viewOf(m).wim);
    otherFolder(m);
    CHECK(!m.wim && wimText(m).empty() && m.wimAfter && m.wimWay == WimWay::Update);
    CHECK(dismWimCommand(L"\\\\srv\\a b") == L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"wim:\\\\srv\\a b\\WinSxS.wim:1\" /LimitAccess");
    CHECK(stepText(L"Compressing", 1ull << 30, 4ull << 30) == L"Compressing: 1.0 GB of 4.0 GB" && stepText(L"Opening files", 5, 20) == L"Opening files: 5 of 20");
    CHECK(has(closeQuestion(Work::Wim).more, "thrown away"));
}

TEST(wim_to_a_named_file) {
    WimJob j(L"wt_same");
    auto file = j.root + L"\\out\\sub\\WinSxS_26H2_Pro_12-26.wim";
    RepairSource s(j.root, j.p);
    buildWimTo(s, file, j.p);                             // makes the folder
    auto files = filesUnder(j.root + L"\\WinSxS");
    auto out = freshDir(L"wt_same_out");
    {
        Wim wim(file, j.p);
        CHECK(wim.images().size() == 1 && wim.name(1) == kRepairImage && has(wim.description(1), "Builds: 26200.2000"));
        wim.extract(1, {L"\\Windows\\WinSxS"}, out);
    }
    CHECK(filesUnder(out + L"\\Windows\\WinSxS") == files && filesUnder(out).size() == files.size());
    for (auto& f : files) CHECK(sha256File(out + L"\\Windows\\WinSxS\\" + f.first) == sha256File(j.root + L"\\WinSxS\\" + f.first));
    CHECK(there(out + L"\\Windows\\WinSxS\\" + comp(L"nofiles", 2000)));
    CHECK(!there(file + kPart) && !there(j.wim()) && !there(j.temp()));
}

TEST(wim_with_a_long_description) {                        // wimlib 1.14.1 wrote behind its buffer from about 8100 characters on
    auto dir = freshDir(L"wim_long_text");
    putFile(dir + L"\\in\\a.txt", "a");
    Progress p;
    const std::wstring text(30000, L'x');
    captureWim(dir + L"\\a.wim", dir + L"\\in", L"\\Windows\\WinSxS", L"name", text, p);
    Wim wim(dir + L"\\a.wim", p);
    CHECK_NOTHROW(wim.verify());
    CHECK(wim.description(1) == text);
}

TEST(wim_target_before_the_work) {
    auto dir = freshDir(L"wt_target");
    CHECK_NOTHROW(requireTarget(dir + L"\\new\\a.wim", 1000));
    CHECK(there(dir + L"\\new") && !there(dir + L"\\new\\a.wim") && !there(dir + L"\\new\\a.wim" + kPart));
    CHECK(has(message([&] { requireTarget(dir + L"\\a.wim", 1ull << 50); }), "free"));
    CHECK(_wsystem((L"icacls \"" + dir + L"\\new\" /deny *S-1-1-0:(WD) >nul").c_str()) == 0);
    CHECK(has(message([&] { requireTarget(dir + L"\\new\\a.wim", 1000); }), "Cannot write"));
    CHECK(_wsystem((L"icacls \"" + dir + L"\\new\" /remove:d *S-1-1-0 >nul").c_str()) == 0);
}

TEST(wim_to_a_file_that_is_there) {
    WimJob j(L"wt_old");
    auto file = j.root + L"\\out.wim", temp = file + kPart;
    putFile(file, "old");
    auto untouched = [&] { auto data = readFile(file); return std::string(data.begin(), data.end()) == "old" && !there(temp); };
    RepairSource s(j.root, j.p);
    for (auto point : {L"wim-written", L"wim-verified"}) {
        { Fault f([&](const std::wstring& at) { if (at == point) throw Error("stopped"); }); CHECK(has(message([&] { buildWimTo(s, file, j.p); }), "stopped") && untouched()); }
        Fault f([&](const std::wstring& at) { if (at == point) j.p.cancel = true; });
        CHECK_THROWS_AS(buildWimTo(s, file, j.p), Cancelled);
        CHECK(untouched());
        j.p.cancel = false;
    }
    std::set<std::wstring> steps;
    j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { steps.insert(what); };
    buildWimTo(s, j.root + L"\\other.wim", j.p);
    CHECK(steps.size() >= 3);
    for (auto& at : steps) {
        j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == at) j.p.cancel = true; };
        CHECK_THROWS_AS(buildWimTo(s, file, j.p), Cancelled);
        CHECK(untouched());
        j.p.cancel = false;
    }
    j.p.step = {};
    {
        Fault f([&](const std::wstring& at) { if (at == L"wim-written") { auto data = readFile(temp); data[300] ^= 0x5A; writeFile(temp, data); } });
        CHECK(message([&] { buildWimTo(s, file, j.p); }) != "(no Error)" && untouched());
    }
    {
        Fault f([&](const std::wstring& at) { if (at == L"wim-written") putFile(j.root + L"\\WinSxS\\new\\late.dll", "late"); });
        CHECK(has(message([&] { buildWimTo(s, file, j.p); }), "out.wim was not made") && untouched());
        fs::remove_all(j.root + L"\\WinSxS\\new");
    }
    {
        Held reader(file);
        bool begun = false;
        Fault f([&](const std::wstring& at) { if (at == L"wim-written") begun = true; });
        CHECK(has(message([&] { buildWimTo(s, file, j.p); }), "in use") && !begun && untouched());         // before the long work, not after it
    }
    buildWimTo(s, file, j.p);
    CHECK(Wim(file, j.p).name(1) == kRepairImage && !there(temp));
    RepairSource empty(j.root + L"\\empty", j.p);
    CHECK(has(message([&] { buildWimTo(empty, j.root + L"\\e.wim", j.p); }), "no repair source"));
}
