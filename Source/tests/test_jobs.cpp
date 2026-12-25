#include "jobs_fakes.h"

TEST(open_creates_nothing) {
    auto dir = freshDir(L"jobs_open_empty");
    Progress p;
    int found = 0;
    putFile(dir + L"\\Patches\\x.msu", "x");
    auto o = openFolder(dir, p, [&](auto& f) { found++; CHECK(f.empty); });
    CHECK(o.empty && o.folder == dir && o.problem.empty() && found == 1 && namesIn(dir).size() == 1);
    o = openFolder(dir + L"\\not there\\WinSxS\\", p, [](auto&) {});
    CHECK(o.empty && o.folder == dir + L"\\not there" && !there(o.folder));
    CHECK_THROWS(openFolder(L"relative", p, [](auto&) {}));
}

TEST(open_existing) {
    Job j(L"jobs_open", {image2000(), image3000()});
    int found = 0;
    auto o = openFolder(j.root + L"\\WinSxS", j.p, [&](auto& f) { found++; CHECK(!f.empty && !f.index && f.family == 26100 && f.levels.size() == 2); });
    CHECK(found == 1 && o.folder == j.root && o.index && o.index->items.size() == 4 && o.bytes > 0 && o.rows.size() == 2 && o.levels == std::vector<uint32_t>({3000, 2000}));
    CHECK(!o.oldStore && !o.oldLists && o.problem.empty() && !there(j.root + L"\\_running.lock"));
    j.p.step = [&](const std::wstring&, uint64_t, uint64_t) { j.p.cancel = true; };          // measuring can be skipped
    o = j.open();
    CHECK(!o.index && o.levels.size() == 2 && o.problem.empty());
    j.p.cancel = false; j.p.step = nullptr;
    fs::create_directories(j.root + L"\\WinSxS_old"); putFile(j.root + L"\\builds_old.csv", "");
    o = j.open();
    CHECK(o.oldStore && o.oldLists);
    fs::create_directories(j.root + L"\\WinSxS\\amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.28000.1_none_0123456789abcdef");
    CHECK(has(j.open().familyProblem, "two Windows families"));
}

TEST(open_list_in_use) {                                  // Review Focus 5
    Job j(L"jobs_open_excel", {image2000()});
    HANDLE h = CreateFileW((j.root + L"\\builds.csv").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    auto o = j.open();
    CloseHandle(h);
    CHECK(!o.empty && o.problem.empty() && has(o.listProblem, "builds.csv") && o.levels.empty() && o.index);
    fs::remove(j.root + L"\\builds.csv");
    o = j.open();
    CHECK(!o.empty && o.listProblem.empty() && o.levels.empty() && o.index);
}

TEST(open_problem) {
    Job j(L"jobs_open_problem", {image2000()});
    putFile(j.root + L"\\_removed\\plan.txt", "damaged");
    auto o = j.open();
    CHECK(has(o.problem, "damaged") && !o.index && !o.empty && o.family == 26100 && o.levels.size() == 1);
    j.o.files = {patch()};
    auto r = j.run();
    CHECK(!r.good && has(r.more, "damaged") && r.reopen && j.asked.empty() && j.builds().size() == 1);
}

TEST(start_in_an_empty_folder) {
    Job j(L"jobs_new");
    j.o.image = image3000(); j.o.files = {patch()};
    auto r = j.run();
    CHECK(r.good && r.reopen && !r.askDelete && has(r.more, "26200.3000") && has(r.more, "KB300") && j.asked.empty());
    CHECK(j.builds() == Builds({L"26200.3000", L"10.0.9999.1"}) && !there(j.root + L"\\WinSxS_old") && !there(j.root + L"\\_staging"));
    r = j.run();                                          // it was filled since the window looked
    CHECK(!r.good && has(r.main, "not empty") && j.builds().size() == 2);
}

TEST(start_empty_bad_image) {                             // without the image there is nothing the patches could go into
    Job j(L"jobs_new_bad");
    putFile(j.root + L"\\bad.wim", "no wim");
    j.o.image = j.root + L"\\bad.wim"; j.o.files = {patch()};
    auto r = j.run();
    CHECK(!r.good && has(r.more, "bad.wim") && r.more.find(L"jobs_patch") == std::wstring::npos && j.builds().empty() && j.open().empty);
}

TEST(small_additions_are_not_0_GB) {
    Job j(L"jobs_small", {image3000()});
    j.o.files = {patch()};
    auto r = j.run();
    CHECK(r.good && has(r.more, "KB300 (10.0.9999.1): 2 files added, 1 KB") && hasNot(r.more, L" GB"));
}

TEST(start_adds_patches) {
    Job j(L"jobs_add", {image3000()});
    j.o.files = {patch(), image2000()};
    auto r = j.run();
    CHECK(r.good && has(r.more, "KB300 (10.0.9999.1): 2 files added") && has(r.more, "26200.2000") && r.more.find(L"26200.3000") == std::wstring::npos);
    r = j.run();
    CHECK(r.good && has(r.more, "loaded already"));
    putFile(j.root + L"\\bad.cab", "no cab");
    j.o.files = {j.root + L"\\bad.cab", image4000()};
    r = j.run();
    CHECK(!r.good && has(r.more, "bad.cab") && has(r.more, "26200.4000"));
    fs::rename(j.root + L"\\WinSxS", j.root + L"\\elsewhere"); fs::remove(j.root + L"\\builds.csv");        // gone since the window looked
    r = j.run();
    CHECK(!r.good && has(r.more, "no repair source") && !there(j.root + L"\\WinSxS"));
}

TEST(start_keep_asks) {
    Job j(L"jobs_keep", {image2000(), image3000(), image4000(), image5000()});
    auto before = j.files();
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.o.files = {patch()};
    auto r = j.run();                                     // No
    CHECK(j.files() == before && !r.good && !r.reopen && has(r.main, "not started") && j.asked.size() == 1);
    if (j.asked.empty()) return;
    CHECK(has(j.asked[0].main, "Remove ") && has(j.asked[0].main, "This cannot be undone.") && has(j.asked[0].more, "Kept: 5000") && has(j.asked[0].more, "4000, 3000, 2000") && !j.asked[0].retry);
    j.answers = {true};
    r = j.run();
    CHECK(r.good && has(r.more, "removed") && has(r.more, "KB300") && j.builds() == Builds({L"26200.5000", L"10.0.9999.1"}) && !there(j.root + L"\\_removed"));
    CHECK(!there(j.root + L"\\WinSxS\\" + comp(L"a", 3000)) && there(j.root + L"\\WinSxS\\" + comp(L"a", 5000)));
}

TEST(start_keep_nothing_to_do) {
    Job j(L"jobs_keep_all", {image2000(), image3000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {2000, 3000};
    auto before = j.files();
    auto r = j.run();
    CHECK(r.good && j.asked.empty() && j.files() == before && has(r.more, "Nothing to clean up"));
}

TEST(start_keep_only_the_list) {                          // the oldest version of everything stays, so nothing goes from the disk
    Job j(L"jobs_keep_list", {image2000(), image3000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {3000}; j.answers = {true};
    auto r = j.run();
    CHECK(r.good && j.asked.size() == 1 && j.builds() == Builds({L"26200.3000"}) && there(j.root + L"\\WinSxS\\" + comp(L"a", 2000)));
    if (j.asked.empty()) return;
    CHECK(j.asked[0].main == L"Take 2000 off the list of builds? This cannot be undone." && has(j.asked[0].more, "Nothing is deleted from the disk") && !has(j.asked[0].more, "KB)"));
    CHECK(has(r.more, "Clean-up: 2000 is off the list, nothing was deleted from the disk."));
}

TEST(start_keep_after_undo) {                             // the numbers on which the user decided are old: show the new ones first
    Job j(L"jobs_keep_undone", {image2000(), image5000()});
    fs::create_directories(j.root + L"\\_removed");
    fs::rename(j.root + L"\\WinSxS\\" + comp(L"a", 2000), j.root + L"\\_removed\\" + comp(L"a", 2000));
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.answers = {true};
    auto r = j.run();
    CHECK(!r.good && r.reopen && has(r.main, "undone") && j.asked.empty() && j.builds().size() == 2 && there(j.root + L"\\WinSxS\\" + comp(L"a", 2000)));
}

TEST(start_failed_download) {                             // it stops before anything in the source is touched
    for (auto mode : {Mode::AddOnly, Mode::KeepBuilds, Mode::StartOver}) {
        Job j(L"jobs_download", {image2000(), image5000()});
        auto before = j.files();
        j.o.mode = mode; j.o.keep = {5000}; j.o.image = image3000(); j.answers = {true};
        j.o.downloadDir = j.root + L"\\Patches";
        j.o.files = {patch()};
        j.o.downloads = {{L"https://example.com/x.msu", L"x.msu", std::string(64, 'A'), ""}};                // refused before any network use
        auto r = j.run();
        CHECK(!r.good && !r.reopen && has(r.main, "download") && has(r.more, "not Microsoft's") && has(r.more, "The repair source was not changed") && j.asked.empty() && j.files() == before);
    }
}

TEST(start_with_a_downloaded_file) {                      // it is there already, so it is only checked
    Job j(L"jobs_downloaded", {image3000()});
    auto dir = freshDir(L"jobs_downloads");
    fs::copy_file(patch(), dir + L"\\t.cab");
    j.o.downloadDir = dir;
    j.o.downloads = {{L"https://a.delivery.mp.microsoft.com/t.cab", L"t.cab", sha256File(patch()), ""}};
    auto r = j.run();
    CHECK(r.good && has(r.more, "KB300") && there(dir + L"\\t.cab"));
    j.p.cancel = true;
    r = j.run();
    CHECK(!r.good && !r.reopen && has(r.main, "Stopped") && has(r.more, "not changed"));
}

TEST(start_over) {
    Job j(L"jobs_over", {image2000()});
    putFile(j.root + L"\\bad.cab", "no cab");
    j.o.mode = Mode::StartOver; j.o.image = image3000(); j.o.files = {patch(), j.root + L"\\bad.cab"};
    bool toldBeforeSwap = false;
    Fault f([&](const std::wstring& at) { if (at == L"swap-started") toldBeforeSwap = j.warned.find(L"bad.cab") != std::wstring::npos && there(j.root + L"\\WinSxS\\" + comp(L"a", 2000)); });
    auto r = j.run();
    CHECK(toldBeforeSwap && !r.good && r.askDelete && has(r.main, "without all patches") && has(r.more, "bad.cab") && has(r.more, "26200.3000") && has(r.more, "KB300"));
    CHECK(j.builds().size() == 2 && there(j.root + L"\\WinSxS_old\\" + comp(L"a", 2000)) && j.asked.empty());
    r = j.run();                                          // the old one is still there
    CHECK(!r.good && !r.askDelete && has(r.more, "Delete it first"));
    r = deleteOldSource(j.root, j.p);
    CHECK(r.good && !there(j.root + L"\\WinSxS_old") && !there(j.root + L"\\builds_old.csv") && j.builds().size() == 2);
}

TEST(start_over_in_use) {
    Job j(L"jobs_over_in_use", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    HANDLE h = CreateFileW((j.root + L"\\WinSxS\\" + comp(L"a", 2000) + L"\\a.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    j.answers = {true, false};                            // Retry, then Cancel
    auto r = j.run();
    CHECK(j.asked.size() == 2 && j.asked[0].retry && has(j.asked[0].more, "in use") && j.warned.empty());
    if (j.asked.empty()) return CloseHandle(h), void();
    CHECK(!r.good && !r.reopen && !r.askDelete && !r.waiting.empty() && has(r.more, "opened") && j.builds() == Builds{L"26200.2000"} && there(j.root + L"\\_new\\complete"));
    CHECK(has(j.open().problem, "in use"));
    CloseHandle(h);
    auto o = j.open();
    CHECK(o.problem.empty() && o.oldStore && o.levels == std::vector<uint32_t>{3000});
}

TEST(start_cancelled) {
    Job j(L"jobs_cancel", {image2000(), image5000()});
    auto before = j.files();
    {
        Fault f([&](const std::wstring& at) { if (at == L"extracted") j.p.cancel = true; });
        j.o.files = {image3000()};
        auto r = j.run();
        CHECK(!r.good && has(r.main, "Stopped") && has(r.more, "not changed") && r.reopen && j.files() == before);
        j.p.cancel = false;
        j.o.mode = Mode::StartOver; j.o.image = image4000();
        r = j.run();
        CHECK(has(r.main, "Stopped") && has(r.more, "not changed") && j.files() == before);
    }
    // While another run has the folder: what that one loaded is not ours
    {
        HANDLE h = CreateFileW((j.root + L"\\_running.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        j.p.cancel = false;
        auto log = j.p.log;
        j.p.log = [&](const std::wstring& m) { log(m); if (m.find(L"Waiting") != std::wstring::npos) j.p.cancel = true; };
        auto r = j.run();
        CloseHandle(h);
        j.p.log = log;
        CHECK(has(r.main, "Stopped") && has(r.more, "had not begun") && hasNot(r.more, L"not changed") && hasNot(r.more, L"26200"));      // the other run changes it
    }
    // What was finished before the stop is named
    j.p.cancel = false;
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.answers = {true};
    Fault f([&](const std::wstring& at) { if (at == L"clean-moved") j.p.cancel = true; });
    auto r = j.run();
    CHECK(has(r.main, "Stopped") && has(r.more, "Clean-up: ") && r.more.find(L"not changed") == std::wstring::npos && j.builds() == Builds{L"26200.5000"});
}

// ---- What is said must be true of the disk ----

TEST(told_clean_up_stopped) {                             // some folders are in _removed already when one is in use
    Job j(L"jobs_told_clean", {image2000(), image3000(), image4000(), image5000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.answers = {true};
    auto all = j.files();
    {
        Held reads(j.root + L"\\WinSxS\\" + comp(L"microsoft-windows-ntdll", 4000) + L"\\microsoft-windows-ntdll.dll");
        auto r = j.run();
        CHECK(!r.good && r.reopen && there(j.root + L"\\_removed\\plan.txt") && j.files() != all);
        CHECK(hasNot(r.more, L"not changed") && has(r.more, "has begun, but is not finished") && has(r.more, "opened again"));
    }
    CHECK(j.open().levels == std::vector<uint32_t>{5000} && !there(j.root + L"\\_removed") && !there(j.root + L"\\WinSxS\\" + comp(L"a", 3000)));          // as the text says
}

TEST(told_clean_up_done) {                                // only the rest of _removed cannot be deleted
    Job j(L"jobs_told_clean_done", {image2000(), image3000(), image5000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.answers = {true};
    std::unique_ptr<Held> reads;
    Fault f([&](const std::wstring& at) { if (at == L"clean-done") reads = std::make_unique<Held>(j.root + L"\\_removed\\" + comp(L"a", 3000) + L"\\a.dll"); });
    auto r = j.run();
    CHECK(reads && !r.good && j.builds() == Builds{L"26200.5000"});
    CHECK(hasNot(r.more, L"not changed") && has(r.more, "The clean-up itself is done") && has(r.more, "Clean-up: ") && hasNot(r.more, L"not finished"));
}

TEST(told_load_not_listed) {                              // all files are in WinSxS, but builds.csv is open in another program
    QuickRetry quick;
    Job j(L"jobs_told_load", {image2000()});
    j.o.files = {image3000()};
    {
        std::unique_ptr<Held> excel;
        Fault f([&](const std::wstring& at) { if (at == L"moved") excel = std::make_unique<Held>(j.root + L"\\builds.csv"); });
        auto r = j.run();
        CHECK(excel && !r.good && has(r.more, "open in another program") && there(j.root + L"\\WinSxS\\" + comp(L"a", 3000)) && j.builds().size() == 1);
        CHECK(hasNot(r.more, L"not changed") && has(r.more, "builds.csv does not list") && has(r.more, "again"));
    }
    auto r = j.run();                                     // as the text says
    CHECK(r.good && j.builds().size() == 2);
}

TEST(told_load_half_moved) {                              // also beside a file that worked, and in an empty folder
    for (bool empty : {false, true}) {
        auto j = empty ? std::make_unique<Job>(L"jobs_told_half") : std::make_unique<Job>(L"jobs_told_half", std::vector{image2000()});
        if (empty) j->o.image = image3000(); else j->o.files = {image3000(), image4000()};
        bool thrown = false;
        {
            Fault f([&](const std::wstring& at) { if (at == L"moving" && !std::exchange(thrown, true)) throw std::runtime_error("the disk is gone"); });
            auto r = j->run();
            CHECK(thrown && !r.good && has(r.more, "the disk is gone") && hasNot(r.more, L"not changed") && hasNot(r.more, L"still no repair source") && has(r.more, "builds.csv does not list"));
            CHECK(empty || (has(r.more, "This was done") && has(r.more, "26200.4000")));
        }
        auto o = j->open();
        CHECK(!o.empty && o.family == 26100 && o.familyProblem.empty());
        j->o.empty = false; j->o.mode = Mode::AddOnly; j->o.files = {image3000()};        // as the text says
        CHECK(j->run().good && there(j->root + L"\\WinSxS\\" + comp(L"a", 3000) + L"\\a.dll") && j->open().levels.size() == (empty ? 1 : 3));
    }
}

TEST(told_list_unreadable) {                              // the first file is in, then builds.csv cannot even be read
    Job j(L"jobs_told_unreadable", {image2000()});
    j.o.files = {image3000(), patch()};
    std::unique_ptr<Held> excel;
    Fault f([&](const std::wstring& at) { if (at == L"space") { excel = std::make_unique<Held>(j.root + L"\\builds.csv", 0); j.p.cancel = true; } });
    auto r = j.run();
    CHECK(excel && has(r.main, "Stopped") && hasNot(r.more, L"not changed") && has(r.more, "builds.csv cannot be read"));
}

TEST(told_stopped_first_load) {                           // there is no source that could have been changed
    Job j(L"jobs_told_first");
    j.o.image = image3000();
    Fault f([&](const std::wstring& at) { if (at == L"extracted") j.p.cancel = true; });
    auto r = j.run();
    CHECK(has(r.main, "Stopped") && has(r.more, "still no repair source") && j.open().empty);
}

TEST(told_swap_halfway) {                                 // a PC reads the new one already, and the old list is in use: neither source can be put in place now
    Job j(L"jobs_told_halfway", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    {
        std::unique_ptr<Held> list, reads;
        Fault f([&](const std::wstring& at) {
            if (at == L"fresh-ready") list = std::make_unique<Held>(j.root + L"\\builds.csv");
            if (at == L"swap-new-1") reads = std::make_unique<Held>(j.root + L"\\WinSxS\\" + comp(L"a", 3000) + L"\\a.dll");
        });
        auto r = j.run();                                 // Cancel
        CHECK(reads && there(j.root + L"\\WinSxS\\" + comp(L"a", 3000)) && there(j.root + L"\\WinSxS_old\\" + comp(L"a", 2000)) && j.asked.size() == 1);
        if (j.asked.empty()) return;
        auto& q = j.asked[0];
        CHECK(q.retry && has(q.main, "not completely in place") && hasNot(q.main, L"old one is in use") && hasNot(q.more, L"using the old") && hasNot(q.more, L"still in place and complete"));
        CHECK(!r.good && !r.reopen && !r.askDelete && has(r.main, "not completely in place") && hasNot(r.more, L"old source stays") && has(r.more, "starting this program"));
        CHECK(has(r.waiting, "not completely in place") && hasNot(r.waiting, L"but not in place"));
    }
    auto o = j.open();                                    // as the text says
    CHECK(o.problem.empty() && o.oldStore && o.levels == std::vector<uint32_t>{3000});
}

TEST(told_swap_errors) {                                  // errors that are not "in use"
    {
        Job j(L"jobs_told_in_the_way", {image2000()});
        j.o.mode = Mode::StartOver; j.o.image = image3000();
        Fault f([&](const std::wstring& at) { if (at == L"swap-old-2") putFile(j.root + L"\\builds.csv", "made by someone else"); });
        auto r = j.run();
        CHECK(!r.good && has(r.more, "Move it somewhere else") && hasNot(r.more, L"not changed") && has(r.more, "not completely in place"));
        fs::rename(j.root + L"\\builds.csv", j.root + L"\\elsewhere");                     // as the text says
        CHECK(j.open().levels == std::vector<uint32_t>{3000});
    }
    Job j(L"jobs_told_new_left", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    std::unique_ptr<Held> scanner;
    Fault f([&](const std::wstring& at) { if (at == L"swap-started") { putFile(j.root + L"\\_new\\x", ""); scanner = std::make_unique<Held>(j.root + L"\\_new\\x"); } });
    auto r = j.run();
    CHECK(scanner && !r.good && r.reopen && hasNot(r.more, L"not changed") && has(r.more, "The new source is in place. The old one is kept as WinSxS_old.") && has(r.more, "26200.3000") && j.builds() == Builds{L"26200.3000"});
}

TEST(told_start_over_stopped) {                           // all of the new one goes, and that is said
    Job j(L"jobs_told_over", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    auto before = j.files();
    Fault f([&](const std::wstring& at) { if (at == L"fresh-loaded") j.p.cancel = true; });
    auto r = j.run();
    CHECK(has(r.main, "Stopped") && has(r.more, "not changed") && has(r.more, "new one is not kept") && j.files() == before);
}

TEST(told_resumed_first) {                                // opening finishes an earlier clean-up, then nothing more is done
    Job j(L"jobs_told_resumed", {image2000(), image3000(), image5000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {5000}; j.answers = {true};
    {
        Fault f([&](const std::wstring& at) { if (at == L"clean-planned") throw std::runtime_error("power cut"); });
        j.run();
    }
    j.o.mode = Mode::AddOnly; j.o.files = {image4000()};
    Fault f([&](const std::wstring& at) { if (at == L"extracted") j.p.cancel = true; });
    auto r = j.run();
    CHECK(has(r.main, "Stopped") && j.builds() == Builds{L"26200.5000"} && hasNot(r.more, L"not changed") && has(r.more, "earlier run"));
}

// ---- The old source ----

TEST(delete_old_says_what_is_left) {
    Job j(L"jobs_delete_old", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    CHECK(j.run().good);
    {
        Held reads(j.root + L"\\WinSxS_old\\" + comp(L"a", 2000) + L"\\a.dll");
        auto r = deleteOldSource(j.root, j.p);
        CHECK(!r.good && has(r.main, "Not all of the old source could be deleted"));
    }
    auto files = j.files();
    j.p.cancel = true;
    auto r = deleteOldSource(j.root, j.p);
    CHECK(has(r.more, "Nothing was deleted") && j.files() == files);
    j.p.cancel = false;
    fs::remove_all(j.root + L"\\WinSxS\\" + comp(L"microsoft-windows-ntdll", 3000));             // now the old one may be the only good one
    files = j.files();
    r = deleteOldSource(j.root, j.p);
    CHECK(!r.good && has(r.main, "Nothing was deleted") && has(r.more, "may be the good one") && j.files() == files);
}

TEST(open_damaged_beside_old) {                           // the advice must not cost the only good source, and following it must work
    for (int kind : {0, 1, 2}) {                          // no ntdll; nothing that is a component; the same without the old lists
        Job j(L"jobs_damaged", {image2000()});
        j.o.mode = Mode::StartOver; j.o.image = image3000();
        CHECK(j.run().good);
        auto store = j.root + L"\\WinSxS\\";
        fs::remove_all(store + comp(L"microsoft-windows-ntdll", 3000));
        if (kind == 1) { fs::remove_all(store + comp(L"a", 3000)); fs::remove_all(store + L"Manifests"); putFile(store + L"x.txt", "x"); }
        if (kind == 2) { fs::remove(j.root + L"\\builds_old.csv"); fs::remove_all(j.root + L"\\builds_old"); }
        auto o = j.open();
        CHECK(!o.empty && o.oldStore && has(o.familyProblem, "may be the good one") && hasNot(o.familyProblem, L"start again"));
        CHECK(has(o.familyProblem, "move these somewhere else: WinSxS, builds.csv, builds. ") && has(o.familyProblem, kind == 2 ? "rename WinSxS_old to WinSxS." : "rename WinSxS_old to WinSxS, builds_old.csv to builds.csv, builds_old to builds."));
        j.o.files = {patch()};                            // neither start over nor delete may go on
        auto files = j.files();
        CHECK(has(j.run().more, "may be the good one") && j.files() == files);
        fs::create_directories(j.root + L"\\elsewhere");
        for (auto name : {L"WinSxS", L"builds.csv", L"builds"}) fs::rename(j.root + L"\\" + name, j.root + L"\\elsewhere\\" + name);
        for (auto [old, name] : {std::pair{L"WinSxS_old", L"WinSxS"}, {L"builds_old.csv", L"builds.csv"}, {L"builds_old", L"builds"}}) if (there(j.root + L"\\" + old)) fs::rename(j.root + L"\\" + old, j.root + L"\\" + name);
        o = j.open();
        CHECK(o.problem.empty() && o.familyProblem.empty() && !o.oldStore && o.family == 26100 && o.levels == (kind == 2 ? std::vector<uint32_t>{} : std::vector<uint32_t>{2000}));
        j.o.mode = Mode::AddOnly;
        CHECK(j.run().good);
    }
}

TEST(open_only_a_list) {                                  // looking at a folder makes nothing in it
    auto dir = freshDir(L"jobs_open_list");
    Progress p;
    putFile(dir + L"\\builds.csv", "");
    auto o = openFolder(dir, p, [](auto&) {});
    CHECK(o.empty && o.problem.empty() && namesIn(dir) == std::vector<std::wstring>{L"builds.csv"});
}

TEST(delete_old_says_when_it_begins) {                    // until then it can be cancelled, and only then
    Job j(L"jobs_delete_begins", {image2000()});
    j.o.mode = Mode::StartOver; j.o.image = image3000();
    CHECK(j.run().good);
    int begun = 0;
    {
        auto h = CreateFileW((j.root + L"\\_running.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        auto log = j.p.log;
        j.p.log = [&](const std::wstring& m) { log(m); if (m.find(L"Waiting") != m.npos) j.p.cancel = true; };
        auto r = deleteOldSource(j.root, j.p, [&] { begun++; });
        CloseHandle(h);
        j.p.log = log;
        CHECK(!begun && has(r.main, "Stopped") && has(r.more, "Nothing was deleted") && there(j.root + L"\\WinSxS_old\\" + comp(L"a", 2000)));
    }
    j.p.cancel = false;
    auto r = deleteOldSource(j.root, j.p, [&] { begun++; j.p.cancel = true; CHECK(there(j.root + L"\\WinSxS_old\\" + comp(L"a", 2000)) && there(j.root + L"\\_running.lock")); });
    CHECK(begun == 1 && r.good && !there(j.root + L"\\WinSxS_old"));
}

TEST(start_over_question) {                               // says which patches go in, and if there are none
    Order o;
    o.mode = Mode::StartOver; o.image = L"D:\\x.iso";
    auto q = startOverQuestion(o);
    CHECK(has(q.more, "D:\\x.iso") && has(q.more, "No patch is ticked") && has(q.more, "only what is in this image") && hasNot(q.more, L"ticked patches"));
    o.downloads = {{L"", L"windows11.0-kb5043080-x64_95.msu", "", ""}, {L"", L"windows11.0-kb5143579-x64_16.msu", "", ""}};
    o.files = {L"D:\\down\\windows11.0-kb5143579-x64_16.msu", L"D:\\My.ISO"};
    q = startOverQuestion(o);
    CHECK(has(q.more, "with 3 ticked: KB5043080, KB5143579, My.ISO.") && hasNot(q.more, L"No patch"));
    o.files.pop_back();
    for (int i = 0; i < 9; i++) o.files.push_back(L"D:\\kb500000" + std::to_wstring(i) + L".msu");
    CHECK(has(startOverQuestion(o).more, "with 11 ticked patches or images."));
}

TEST(keep_question_names_what_comes_back) {
    Job j(L"jobs_keep_back", {image2000(), image3000(), image4000()});
    j.o.mode = Mode::KeepBuilds; j.o.keep = {4000};
    j.run();
    CHECK(j.asked.size() == 1 && hasNot(j.asked[0].more, L"ticked in the list of patches"));
    j.o.back = {L"KB1 (build 3000)"};
    j.run();
    CHECK(has(j.asked[1].more, "KB1 (build 3000) is ticked in the list of patches, so this build is loaded again after the clean-up."));
    j.o.back = {L"KB1 (build 3000)", L"KB2 (build 2000)"};
    j.run();
    CHECK(has(j.asked[2].more, "KB1 (build 3000), KB2 (build 2000) are ticked in the list of patches, so these builds are loaded again after the clean-up."));
}

TEST(close_questions) {                                   // each says what is left after it
    auto more = [](Work w) { return closeQuestion(w).more; };
    CHECK(has(more(Work::StartOver), "thrown away") && has(more(Work::StartOver), "old one stays") && hasNot(more(Work::StartOver), L"Files that are loaded completely stay"));
    CHECK(has(more(Work::Wait), "nothing is deleted") && hasNot(more(Work::Wait), L"another run") && hasNot(more(Work::Wait), L"cannot be stopped"));
    CHECK(has(more(Work::Delete), "cannot be stopped") && has(closeQuestion(Work::Delete).main, "when this is done"));
    CHECK(has(more(Work::Add), "in work is left out") && hasNot(more(Work::Add), L"clean-up") && has(more(Work::Keep), "clean-up that has begun is finished first"));
}

TEST(free_space) {
    auto here = freeSpace(freshDir(L"jobs_space")), later = freeSpace(freshDir(L"jobs_space") + L"\\not\\there");
    CHECK(here && later && *here > 0 && *later > 0);
    CHECK(!freeSpace(L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\x"));
}
