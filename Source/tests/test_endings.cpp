// What the window holds after each ending of Start, and what pressing Start once more does: the real jobs, and the model as the window keeps it
#include "jobs_fakes.h"

namespace {

struct Session {                                          // the image of build 2000, and patches for 3000 and 4000 that are found and downloaded already
    Job j;
    Model m;
    std::vector<std::wstring> patches;
    Session(const wchar_t* name, bool fromDisk = false) : j(name, {image2000()}) {
        m.downloadDir = freshDir((std::wstring(name) + L"_downloads").c_str());
        j.answers = {true};
        look();
        std::vector<CatalogEntry> found;
        std::vector<CatalogFile> files;
        for (int n : {4000, 3000}) {
            auto number = std::to_string(n), folder = utf8(comp(L"a", n));
            auto cab = makeCab(freshDir(L"endings_cab"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_RollupFix\" version=\"26100." + number + ".1.1\" processorArchitecture=\"amd64\" language=\"neutral\" />"
                "<package identifier=\"KB500" + number + "\" releaseType=\"Update\"></package></assembly>"}, {folder + ".manifest", "<assembly><file name=\"a.dll\" /></assembly>"}, {folder + "\\a.dll", number}});
            auto kb = L"KB500" + std::to_wstring(n), file = L"windows11.0-" + kb + L"-x64.cab";
            patches.push_back(m.downloadDir + L"\\" + file);
            fs::copy_file(cab, patches.back());
            found.push_back({"id" + number, kb, kb, "2026-12-10", 1, (uint32_t)n});
            files.push_back({L"https://a.delivery.mp.microsoft.com/" + file, file, sha256File(cab), ""});
        }
        if (fromDisk) addLocal(m, patches);
        else addFound(m, found);
        if (!fromDisk) for (size_t i = 0; i < 2; i++) applyFiles(m, i, {files[i]});
    }
    void look() {
        afterOpen(m, openFolder(j.root, j.p, [&](const Opened& o) { afterOpen(m, o); }));
        refresh(m);
    }
    Result start() {
        CHECK(viewOf(m).start);
        j.o = orderOf(m);
        auto r = j.run();
        afterStart(m, r);
        refresh(m);
        if (r.reopen) look();
        return r;
    }
    void keep2000(bool again) {                           // the other two builds go; again: their patches are ticked by hand
        m.mode = Mode::KeepBuilds; m.ticked = {2000};
        if (again) tick(m, 0, true), tick(m, 1, true);
        refresh(m);
    }
    std::wstring state() const {
        std::wstring s = modeOf(m) == Mode::KeepBuilds ? L"keep |" : modeOf(m) == Mode::AddOnly ? L"add |" : L"over |";
        for (auto b : m.levels) s += L" " + std::to_wstring(b) + (m.ticked.contains(b) ? L"+" : L"-");
        s += L" |";
        for (auto& p : m.patches) if (p.ticked) s += L" " + p.entry.kb;
        return s;
    }
};

bool is(const std::wstring& state, const wchar_t* wanted) { if (state == wanted) return true; printf("  got: %s\n", utf8(state).c_str()); return false; }
std::function<void(const std::wstring&)> at(const wchar_t* point, int time, std::function<void()> f) {
    return [=, n = 0](const std::wstring& here) mutable { if (here == point && ++n == time) f(); };
}
const wchar_t* const kAll = L"add | 4000+ 3000+ 2000+ |";
const wchar_t* const kBothWanted = L"add | 2000+ | KB5004000 KB5003000";
const wchar_t* const kAsBefore = L"keep | 4000- 3000- 2000+ | KB5004000 KB5003000";

}

TEST(dropped_patches_stay_away) {                         // found, loaded, dropped, and one of them wanted after all
    Session s(L"endings_dropped");
    CHECK(is(s.state(), L"add | 2000+ | KB5004000 KB5003000"));
    s.start();
    CHECK(is(s.state(), kAll) && there(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000)));
    s.keep2000(false);
    s.start();
    CHECK(is(s.state(), L"add | 2000+ |") && !there(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000)) && hasNot(s.j.asked.back().more, L"ticked in the list of patches"));
    tick(s.m, 0, true); tick(s.m, 1, true); refresh(s.m);
    s.start();
    CHECK(is(s.state(), kAll));
    s.keep2000(false);
    tick(s.m, 1, true); refresh(s.m);
    CHECK(has(s.start().more, "KB5003000 (26100.3000): "));                   // news, although the same build was there a minute ago
    CHECK(is(s.state(), L"add | 3000+ 2000+ |") && there(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000)) && !there(s.j.root + L"\\WinSxS\\" + comp(L"a", 4000)));
    CHECK(has(s.j.asked.back().more, "KB5003000 (build 3000) is ticked in the list of patches"));
}

// After each: the state, and that Start once more, with nothing else clicked, removes nothing that this one loaded
TEST(ending_all_done) {
    for (bool disk : {false, true}) {
        Session s(L"endings_done", disk);
        s.start(); s.keep2000(true);
        CHECK(s.start().good && is(s.state(), kAll) && !viewOf(s.m).start);
        s.m.mode = Mode::KeepBuilds; refresh(s.m);        // chosen later: nothing is unticked that the user has not unticked since
        auto asked = s.j.asked.size();
        s.start();
        CHECK(s.j.asked.size() == asked && s.j.builds().size() == 3);
    }
}

TEST(ending_one_failed) {
    for (bool disk : {false, true}) {
        Session s(L"endings_failed", disk);
        s.start(); s.keep2000(true);
        {
            Fault f(at(L"space", 2, [] { throw std::runtime_error("the disk is gone"); }));
            auto r = s.start();
            CHECK(!r.good && has(r.more, "Clean-up: ") && has(r.more, "1 of 2"));
        }
        auto left = s.j.builds().size() == 2 && s.j.builds()[1] == L"26100.3000" ? L"add | 3000+ 2000+ | KB5004000" : L"add | 4000+ 2000+ | KB5003000";
        CHECK(is(s.state(), left));
        auto asked = s.j.asked.size();
        CHECK(s.start().good && is(s.state(), kAll) && s.j.asked.size() == asked);
    }
}

TEST(ending_one_failed_nothing_to_clean_up) {
    Session s(L"endings_failed_nothing");
    s.m.mode = Mode::KeepBuilds; refresh(s.m);
    Fault f(at(L"space", 2, [] { throw std::runtime_error("the disk is gone"); }));
    CHECK(!s.start().good && s.j.asked.empty() && s.state().starts_with(L"add |") && s.m.levels.size() == 2 && s.m.ticked.size() == 2);
    CHECK(s.start().good && is(s.state(), kAll));
}

TEST(ending_cancel_after_the_clean_up) {
    for (auto point : {L"clean-moved", L"moved"}) {       // before any patch; after the first one
        Session s(L"endings_cancel");
        s.start(); s.keep2000(true);
        {
            Fault f(at(point, 1, [&] { s.j.p.cancel = true; }));
            CHECK(has(s.start().main, "Stopped"));
        }
        s.j.p.cancel = false;
        s.look();
        if (s.j.builds().size() == 1) CHECK(is(s.state(), kBothWanted));
        else CHECK(is(s.state(), s.j.builds()[1] == L"26100.3000" ? L"add | 3000+ 2000+ | KB5004000" : L"add | 4000+ 2000+ | KB5003000"));
        CHECK(s.start().good && is(s.state(), kAll));
    }
}

TEST(ending_clean_up_interrupted) {                       // opening the folder finishes it, at once or later
    for (bool later : {false, true}) {
        Session s(L"endings_interrupted");
        s.start(); s.keep2000(true);
        std::unique_ptr<Held> reads;
        {
            Fault f(at(L"clean-planned", 1, [&] { if (later) reads = std::make_unique<Held>(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000) + L"\\a.dll"); else throw std::runtime_error("power cut"); }));
            CHECK(has(s.start().more, "not finished"));
        }
        if (later) {
            CHECK(!s.m.problem.empty() && !viewOf(s.m).start);
            reads.reset();
            s.look();
        }
        CHECK(is(s.state(), kBothWanted) && s.m.problem.empty());
        CHECK(s.start().good && is(s.state(), kAll));
    }
}

TEST(ending_rest_not_deleted) {                           // the clean-up is done, only _removed is still there, and no patch was loaded
    Session s(L"endings_rest");
    s.start(); s.keep2000(true);
    std::unique_ptr<Held> reads;
    {
        Fault f(at(L"clean-done", 1, [&] { reads = std::make_unique<Held>(s.j.root + L"\\_removed\\" + comp(L"a", 3000) + L"\\a.dll"); }));
        CHECK(has(s.start().more, "The clean-up itself is done"));
    }
    reads.reset();
    s.look();
    CHECK(is(s.state(), kBothWanted));
    CHECK(s.start().good && is(s.state(), kAll));
    s.keep2000(false);                                    // unticked after a clean-up of which something is left: that is another wish
    putFile(s.j.root + L"\\_removed\\done.txt", "");
    s.look();
    CHECK(is(s.state(), L"keep | 4000- 3000- 2000+ |") && !there(s.j.root + L"\\_removed"));
}

TEST(ending_before_the_clean_up) {                        // No; Cancel; a failed download: all stays as the user set it, and Start asks again
    for (int how : {0, 1, 2}) {
        Session s(L"endings_before");
        s.start(); s.keep2000(true);
        auto files = s.j.files();
        auto good = s.m.patches[0].files;
        if (how == 0) s.j.answers = {false};
        if (how == 1) s.j.p.cancel = true;
        if (how == 2) s.m.patches[0].files = {{L"https://example.com/kb5004000.msu", L"kb5004000.msu", std::string(64, 'A'), ""}};       // refused before any network use
        CHECK(!s.start().good && s.j.files() == files);
        s.j.answers = {true}; s.j.p.cancel = false; s.m.patches[0].files = good; refresh(s.m);
        CHECK(is(s.state(), kAsBefore));
        auto asked = s.j.asked.size();
        CHECK(s.start().good && s.j.asked.size() == asked + 1 && is(s.state(), kAll));
    }
}

TEST(ending_undone) {                                     // an earlier clean-up was put back: this one did not begin, and asks with the new sizes
    Session s(L"endings_undone");
    s.start(); s.keep2000(true);
    fs::create_directories(s.j.root + L"\\_removed");
    fs::rename(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000), s.j.root + L"\\_removed\\" + comp(L"a", 3000));
    CHECK(has(s.start().main, "undone") && is(s.state(), kAsBefore) && there(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000)));
    CHECK(s.start().good && is(s.state(), kAll));
}

TEST(ending_earlier_one_finished_then_no) {               // Start finds a clean-up that another run left, and finishes it. Then the user says No to this one
    Session s(L"endings_earlier");
    s.start();
    {
        Fault f([](const std::wstring& here) { if (here == L"clean-planned") throw std::runtime_error("power cut"); });
        s.j.o = {}; s.j.o.folder = s.j.root; s.j.o.mode = Mode::KeepBuilds; s.j.o.keep = {2000, 4000};
        s.j.run();
    }
    s.keep2000(false);
    s.j.answers = {false};
    auto r = s.start();
    CHECK(!r.good && has(r.more, "finished first") && is(s.state(), L"add | 4000+ 2000+ |"));
}

TEST(ending_only_patches_added) {                         // no clean-up: what the user has unticked stays so
    Session s(L"endings_added");
    tick(s.m, 0, false); refresh(s.m);
    s.start();
    s.m.mode = Mode::KeepBuilds; s.m.ticked = {2000}; refresh(s.m);
    s.m.mode = Mode::AddOnly; tick(s.m, 0, true); refresh(s.m);
    CHECK(s.start().good && is(s.state(), L"add | 4000+ 3000- 2000+ |"));
}

TEST(ending_started_over) {                               // another source: what was unticked in the old one says nothing about it
    Session s(L"endings_over", true);
    s.start(); s.keep2000(true);
    s.m.mode = Mode::StartOver; s.m.image = image2000(); s.m.imageFamily = 26100; s.m.imageLevel = 2000; refresh(s.m);
    auto r = s.start();
    CHECK(r.good && r.askDelete && is(s.state(), kAll));
}

TEST(ending_undo_stuck) {                                 // an earlier clean-up is being put back, and a file is in use: that is none that was carried out, so what the user has unticked stays so
    for (bool opening : {false, true}) {
        Session s(L"endings_undo_stuck");
        s.start(); s.keep2000(false);
        s.j.o = orderOf(s.m);
        {
            Fault f(at(L"clean-moved", 1, [] { throw std::runtime_error("power cut"); }));
            s.j.run();
        }
        History(s.j.root).add({L"10.0.9366.1", L"KB5137282", L"", 1, 0, 0, L"0", L"net.msu", std::wstring(64, L'A')}, {});              // another run has loaded this since
        {
            Held reads(s.j.root + L"\\_removed\\" + comp(L"a", 3000) + L"\\a.dll");
            if (opening) s.look();
            else CHECK(has(s.start().main, "could not start"));
            CHECK(there(s.j.root + L"\\_removed\\undone.txt") && !s.m.problem.empty());
        }
        s.look();
        CHECK(is(s.state(), L"keep | 4000- 3000- 2000+ |") && s.m.problem.empty() && there(s.j.root + L"\\WinSxS\\" + comp(L"a", 3000)));
    }
}

TEST(ending_other_run_cleans_up_then_no) {                // another run finishes its clean-up while Start waits for the folder. After a No the window must not go on with the builds from before
    struct Poll { std::chrono::milliseconds old = std::exchange(RepairSource::lockPoll, std::chrono::milliseconds(20)); ~Poll() { RepairSource::lockPoll = old; } } quick;
    Session s(L"endings_other_run");
    s.start();
    s.j.o = {}; s.j.o.folder = s.j.root; s.j.o.mode = Mode::KeepBuilds; s.j.o.keep = {2000, 4000};
    {
        Fault f(at(L"clean-planned", 1, [] { throw std::runtime_error("power cut"); }));
        s.j.run();
    }
    s.keep2000(false);
    s.j.answers = {false};
    auto lock = CreateFileW((s.j.root + L"\\_running.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    auto log = s.j.p.log;
    s.j.p.log = [&](const std::wstring& m) {
        log(m);
        if (m.find(L"Waiting for it to finish") == m.npos) return;
        History history(s.j.root);
        finishKeep(s.j.root, history, s.j.p);             // what the other run does, which has the lock
        CloseHandle(lock);
    };
    auto r = s.start();
    CHECK(!r.good && has(r.more, "You answered No") && is(s.state(), L"add | 4000+ 2000+ |"));
}
