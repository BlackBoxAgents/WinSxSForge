// The jobs of the image workflow, on small images and updates
#include "jobs_fakes.h"
#include "tasks.h"
#include "image_fakes.h"
#include "components.h"
#include "wimlist.h"
#include <algorithm>
#include <mutex>
#include <set>
#include <thread>

namespace {

struct Settings {                                         // the list of downloads goes there
    wchar_t old[MAX_PATH]{};
    explicit Settings(const wchar_t* name) { GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH); SetEnvironmentVariableW(L"LOCALAPPDATA", freshDir((std::wstring(name) + L"_settings").c_str()).c_str()); }
    ~Settings() { SetEnvironmentVariableW(L"LOCALAPPDATA", old); }
};
struct Bench {
    Settings settings;
    std::wstring dir; Progress p; std::wstring log; std::vector<Question> asked; Answer answer = false; std::function<Answer(const Question&)> reply;
    BuildOrder o; std::vector<std::pair<size_t, StepState>> steps;
    explicit Bench(const wchar_t* name, const std::wstring& image = image2000()) : settings(name), dir(freshDir(name)) {
        p.log = [this](const std::wstring& m) { log += m + L"\n"; };
        o.work = dir + L"\\Work"; o.wim = dir + L"\\WIM\\a.wim"; o.downloads = dir + L"\\Downloads";
        o.image = readRow({image}, p).file;
        o.edition = o.image.editions.at(0);
        o.replace = true;
    }
    Ask ask() { return [this](const Question& q) { asked.push_back(q); return reply ? reply(q) : answer; }; }
    void stage() { o.temp = runStage(o.work, o.image, o.edition, p).path; }
    void add(const std::wstring& file) { auto i = peekAll({file}, 26100, p); o.updates.push_back(i.good.at(0).info); }
    BuildResult build() { return runBuild(o, p, ask(), [this](size_t n, StepState s) { steps.push_back({n, s}); }); }
    bool noLeftovers() const { return !there(o.wim + kPart); }
};
int64_t ago(int days) { FILETIME now; GetSystemTimeAsFileTime(&now); return ((int64_t)now.dwHighDateTime << 32 | now.dwLowDateTime) - days * 864000000000ll; }
void age(const std::wstring& file, int days) {
    const auto t = ago(days);
    FILETIME f{(DWORD)t, (DWORD)(t >> 32)};
    HANDLE h = CreateFileW(file.c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    SetFileTime(h, &f, &f, &f); CloseHandle(h);
}

}

TEST(tasks_rows_of_the_list) {
    Progress p;
    auto dir = freshDir(L"tasks_rows");
    CHECK(readRow({dir + L"\\none.iso"}, p).state == ReadState::Gone && readRow({L"Q:\\none\\x.iso"}, p).state == ReadState::Gone);
    putFile(dir + L"\\bad.wim", "rubbish");
    auto bad = readRow({dir + L"\\bad.wim"}, p);
    CHECK(bad.state == ReadState::Failed && !bad.why.empty() && bad.why.find(L'\n') == std::wstring::npos);
    auto good = readRow({image2000(), L"D:\\x"}, p);
    CHECK(good.state == ReadState::Ready && good.file.editions.size() == 1 && good.dir == L"D:\\x");
    { Held h(dir + L"\\bad.wim", 0); CHECK(readRow({dir + L"\\bad.wim"}, p).state == ReadState::Failed); }
}
TEST(tasks_updates_are_looked_into) {
    Progress p;
    auto dir = freshDir(L"tasks_peek");
    putFile(dir + L"\\sub\\a.CAB", "rubbish"); putFile(dir + L"\\b.msu", "x"); putFile(dir + L"\\c.txt", "x");
    CHECK(updatesUnder(dir, p).files.size() == 2);
    auto r = peekAll({patch(), dir + L"\\sub\\a.CAB"}, 26100, p);
    CHECK(r.good.at(0).info.unpack == 3 * r.good.at(0).info.size);
    CHECK(r.good.size() == 1 && r.bad.size() == 1 && r.bad[0].file == dir + L"\\sub\\a.CAB" && !r.bad[0].why.empty());
    p.cancel = true;
    CHECK_THROWS_AS(peekAll({patch()}, 26100, p), Cancelled);
}
TEST(tasks_build_from_start_to_end) {
    Bench w(L"tasks_build");
    w.stage();
    w.add(patch());
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && there(w.o.wim) && r.bytes && r.wim == w.o.wim && r.in.size() == 1 && r.temp == w.o.temp && w.asked.empty() && w.noLeftovers());
    std::set<size_t> done;
    for (auto& [n, s] : w.steps) { CHECK(s != StepState::Failed); if (s == StepState::Done) done.insert(n); }
    CHECK(done.size() == stepsOf(w.o, 0).size());
    CHECK(std::ranges::is_sorted(w.steps, {}, [](auto& s) { return s.first; }));
    CHECK(tempFolders(w.o.work).at(0).wimMade);
    auto again = w.build();                               // the same once more: nothing is loaded twice
    CHECK(again.end == BuildResult::End::Made && History(w.o.temp).rows().size() == 2);
}
TEST(tasks_build_stages_by_itself) {
    Bench w(L"tasks_build_stage");
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && !r.temp.empty() && there(w.o.wim));
}
TEST(tasks_an_update_that_fails) {
    Bench w(L"tasks_fails");
    w.stage();
    auto bad = w.dir + L"\\bad.cab";
    putFile(bad, "rubbish");
    UpdateInfo u; u.file = bad; u.kb = L"KB9";
    w.o.updates = {u};
    w.add(patch());
    auto r = w.build();                                   // No
    CHECK(r.end == BuildResult::End::Stopped && !there(w.o.wim) && w.asked.size() == 1 && ::has(w.asked[0].more, "KB9") && w.asked[0].retry && w.asked[0].goOn && r.in.size() == 1);
    CHECK(std::ranges::count(w.steps, std::pair<size_t, StepState>{1, StepState::Failed}) == 1 && std::ranges::count(w.steps, std::pair<size_t, StepState>{2, StepState::Done}) == 1);
    w.answer = true;
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && there(w.o.wim) && r.remarks.size() == 1 && ::has(r.remarks[0], "KB9"));
}
TEST(tasks_an_update_that_cannot_be_reached) {            // on a share that is away: like one that is missing
    Bench w(L"tasks_unreachable");
    w.stage();
    UpdateInfo u; u.file = L"\\\\127.0.0.1\\forge_no_such_share\\kb9.cab"; u.kb = L"KB9";
    CHECK_THROWS(present(u.file));
    w.o.updates = {u};
    w.add(patch());
    w.answer = true;
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 1 && ::has(w.asked[0].more, "KB9") && r.in == std::vector<std::wstring>{patch()} && r.remarks.size() == 1 && ::has(r.remarks[0], "KB9"));
    // It is in the folder already, so its file is not needed
    { RepairSource s(w.o.temp, w.p); s.history().add({L"26100.9", L"KB9", L"", 1, 0, 0, L"0", u.file, L"ABC"}, {comp(L"net", 300)}); }
    w.asked.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.empty() && r.remarks.empty() && r.in.size() == 2);
}
TEST(tasks_folder_made_anew_needs_the_files) {            // else a whole folder is deleted for one that has less
    Bench w(L"tasks_anew");
    const auto off = w.dir + L"\\kb300.cab", stays = w.dir + L"\\kb301.cab";
    fs::copy_file(patch(), off), fs::copy_file(twoParts(), stays);
    w.add(off), w.add(stays);
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in.size() == 2);
    const auto temp = r.temp, taken = temp + L"\\WinSxS\\" + comp(L"other", 300);
    w.o.fresh = temp, w.o.in = r.in, w.o.updates.erase(w.o.updates.begin());   // the first one was taken off
    fs::rename(stays, stays + L".away");
    putFile(temp + L"\\WinSxS\\mark", "x");
    r = w.build();                                        // No
    CHECK(r.end == BuildResult::End::Stopped && w.asked.size() == 1 && ::has(w.asked[0].main, "made anew") && ::has(w.asked[0].more, "KB301") && w.asked[0].retry && w.asked[0].goOn);
    CHECK(there(temp + L"\\WinSxS\\mark") && r.temp == temp && r.in == w.o.in && r.remarks.empty());
    w.asked.clear();
    w.reply = [&](const Question&) { fs::rename(stays + L".away", stays); return Answer::Retry; };
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 1 && r.temp == temp && r.in == std::vector<std::wstring>{stays} && there(taken) && !there(temp + L"\\WinSxS\\mark"));
    w.o.updates.push_back(w.o.updates[0]);
    w.o.updates[0].file = off, w.o.updates[0].kb = L"KB300";
    w.o.in = r.in;
    w.o.fresh = temp;
    fs::remove(off);                                      // go on without it, here and at the end
    w.asked.clear(), w.reply = nullptr, w.answer = true;
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 2 && r.in == std::vector<std::wstring>{stays} && there(taken));
}
TEST(tasks_what_failed_is_tried_again) {                  // from the question at the end
    Bench w(L"tasks_again");
    w.stage();
    UpdateInfo u; u.file = w.dir + L"\\late.cab"; u.kb = L"KB9";
    putFile(u.file, "rubbish");
    w.o.updates = {u};
    w.reply = [&](const Question&) { if (w.asked.size() == 2) fs::copy_file(patch(), u.file, fs::copy_options::overwrite_existing); return Answer::Retry; };
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 2 && r.remarks.empty() && r.in == std::vector<std::wstring>{u.file});
    CHECK(there(w.o.temp + L"\\WinSxS\\" + comp(L"net", 300)));
}
TEST(tasks_the_checkpoint_asks_at_once) {                 // all that come after build on it
    Bench w(L"tasks_checkpoint");
    w.stage();
    UpdateInfo u; u.file = w.dir + L"\\bad.cab"; u.kb = kCheckpointKb;
    putFile(u.file, "rubbish");
    w.o.updates = {u};
    w.add(patch());
    auto r = w.build();                                   // Stop
    CHECK(r.end == BuildResult::End::Stopped && w.asked.size() == 1 && w.asked[0].retry && w.asked[0].goOn && r.in.empty() && r.temp == w.o.temp && !there(w.o.wim) && r.remarks.size() == 1);
    w.asked.clear();
    w.answer = true;                                      // go on without it, also at the end
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 2 && r.in.size() == 1 && r.remarks.size() == 1 && ::has(r.remarks[0], "KB5043080"));
}
static const std::string kCheckpointFile = [] { std::string s; for (int i = 0; i < 4000; i++) s += (char)(i * i % 251 + i / 7); return s; }();
// A patch of component a, whose file is a difference to the one in KB5043080
static std::wstring needsCheckpoint() {
    auto a = utf8(comp(L"a", 3000));
    auto delta = withPrefix(makeDelta(kCheckpointFile, kCheckpointFile + "3000"));
    return makeCab(freshDir(L"tasks_needs"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_RollupFix\" version=\"26100.3000.1.1\" processorArchitecture=\"amd64\" language=\"neutral\" />"
        "<package identifier=\"KB3000\" releaseType=\"Update\"></package></assembly>"}, {a + ".manifest", listing("a.dll", kCheckpointFile + "3000")}, {a + "\\f\\a.dll", std::string(delta.begin(), delta.end())}});
}
static std::wstring checkpoint() {
    auto a = utf8(comp(L"a", 1742));
    return makeCab(freshDir(L"tasks_checkpoint_cab"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_RollupFix\" version=\"26100.1742.1.1\" processorArchitecture=\"amd64\" language=\"neutral\" />"
        "<package identifier=\"KB5043080\" releaseType=\"Update\"></package></assembly>"}, {a + ".manifest", listing("a.dll", kCheckpointFile)}, {a + "\\a.dll", kCheckpointFile}});
}
static std::wstring needsNothing() { return makeCab(freshDir(L"tasks_third"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_DotNetRollup\" version=\"10.0.9999.3\" processorArchitecture=\"amd64\" language=\"neutral\" />"
    "<package identifier=\"KB302\" releaseType=\"Update\"></package></assembly>"}, {utf8(comp(L"third", 300)) + ".manifest", listing("x.dll", "x")}, {utf8(comp(L"third", 300)) + "\\x.dll", "x"}}); }
TEST(tasks_what_came_late_completes_the_others) {         // KB5043080 goes in only at the question at the end: what was added before it has gaps until then
    Bench w(L"tasks_late_checkpoint");
    w.stage();
    UpdateInfo u; u.file = w.dir + L"\\late.cab"; u.kb = kCheckpointKb;
    putFile(u.file, "rubbish");
    const auto good = checkpoint();
    w.o.updates = {u};
    w.add(needsCheckpoint());
    w.reply = [&](const Question&) -> Answer {
        if (w.asked.size() == 1) return true;             // go on without it
        fs::copy_file(good, u.file, fs::copy_options::overwrite_existing);
        return Answer::Retry;
    };
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 2 && r.remarks.empty() && r.in.size() == 2);
    CHECK(there(w.o.temp + L"\\WinSxS\\" + comp(L"a", 3000) + L"\\a.dll"));
    for (auto& row : History(w.o.temp).rows()) CHECK(!row.skipped);
}
TEST(tasks_folder_is_not_whole_while_an_update_goes_in) { // a power cut while the question is open, for one
    struct Quick { std::chrono::seconds old = RepairSource::moveFor; Quick() { RepairSource::moveFor = std::chrono::seconds(0); } ~Quick() { RepairSource::moveFor = old; } } quick;
    Bench w(L"tasks_not_whole");
    w.stage();
    w.add(twoParts());
    std::unique_ptr<Held> scanner;
    bool whole = true, asked = false;
    Fault f([&](const std::wstring& at) { if (at == L"moving" && !scanner) for (auto n : {L"net", L"other"}) if (auto file = w.o.temp + L"\\_staging\\Windows\\WinSxS\\" + comp(n, 300) + L"\\x.dll"; there(file)) scanner = std::make_unique<Held>(file); });
    w.reply = [&](const Question& q) { asked = true; whole = tempFolders(w.o.work).at(0).staged; CHECK(!q.goOn); scanner.reset(); return Answer::Retry; };
    auto r = w.build();
    CHECK(asked && !whole && r.end == BuildResult::End::Made && r.temp == w.o.temp && tempFolders(w.o.work).at(0).staged);
    // Nothing to be put right after one that fails whole
    w.reply = nullptr, w.answer = true;
    UpdateInfo u; u.file = w.dir + L"\\bad.cab"; u.kb = L"KB9";
    putFile(u.file, "rubbish");
    w.o.updates.push_back(u);
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.temp == w.o.temp && tempFolders(w.o.work).at(0).staged);
}
TEST(tasks_a_lost_file_is_not_forgotten) {                // when an update goes in after it was lost, and when that build is stopped
    Bench w(L"tasks_lost_file");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made);
    const auto lost = w.o.temp + L"\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll", other = w.o.temp + L"\\WinSxS\\" + comp(L"a", 2000) + L"\\a.dll", temp = w.o.temp;
    fs::remove(lost), putFile(other, "damaged");
    w.add(twoParts());
    int listings = 0;
    w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Listing the files" && ++listings) w.p.cancel = true; };
    auto r = w.build();                                   // a cancel while the list is written: the update is in, and the folder can be used
    CHECK(listings == 1 && r.end == BuildResult::End::Stopped && r.temp == temp && r.in.size() == 2 && tempFolders(w.o.work).at(0).staged && w.asked.empty());
    w.p.cancel = false, w.p.step = nullptr;
    for (int i = 0; i < 2; i++) {                         // answered with No, so asked again
        w.asked.clear();
        r = w.build();
        CHECK(r.end == BuildResult::End::Stopped && r.temp == temp && w.asked.size() == 1 && ::has(w.asked[0].more, "net.dll is missing") && ::has(w.asked[0].more, "a.dll has another size"));
    }
    // One is there again
    putFile(other, "2000");
    const auto third = w.dir + L"\\third.cab";
    fs::copy_file(needsNothing(), third);
    w.add(third);
    w.asked.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Stopped && w.asked.size() == 1 && ::has(w.asked[0].more, "net.dll is missing") && hasNot(w.asked[0].more, L"a.dll"));
    putFile(lost, "net");
    w.asked.clear();
    CHECK(w.build().end == BuildResult::End::Made && w.asked.empty());
}
TEST(tasks_a_loss_that_cannot_be_written_down) {          // then no WIM is made of the folder, and it is staged again
    enum How { Plain, CancelIt, OneFails };
    for (auto how : {Plain, CancelIt, OneFails}) {
        Bench w(L"tasks_loss_unwritten");
        w.stage();
        w.add(patch());
        CHECK(w.build().end == BuildResult::End::Made);
        const auto lost = w.o.temp + L"\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll";
        fs::remove(lost);
        w.add(twoParts());
        if (how == OneFails) {
            UpdateInfo u; u.file = w.dir + L"\\bad.cab"; u.kb = L"KB9";
            putFile(u.file, "rubbish");
            w.o.updates.push_back(u);
            w.answer = true;
        }
        BuildResult r;
        {
            Held list(w.o.temp + L"\\WinSxSForge.files");
            if (how == CancelIt) w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Listing the files") w.p.cancel = true; };
            r = w.build();
        }
        const std::string text = "Files were missing in the temporary folder, so it will be staged again";
        if (how == CancelIt) CHECK(r.end == BuildResult::End::Stopped && r.remarks.size() == 1 && ::has(r.remarks[0], text.c_str()));
        else CHECK(r.end == BuildResult::End::Failed && ::has(r.main, text.c_str()));
        CHECK(w.asked.size() == (how == OneFails ? 1u : 0u) && r.wim.empty() && r.temp.empty() && !tempFolders(w.o.work).at(0).staged);
        w.p.cancel = false, w.p.step = nullptr, w.asked.clear();
        w.o.temp.clear();                                 // as the window does then
        if (how == OneFails) w.o.updates.pop_back();
        r = w.build();
        CHECK(r.end == BuildResult::End::Made && w.asked.empty() && r.remarks.empty() && there(lost));
    }
}
TEST(tasks_a_folder_without_a_list_gets_one) {            // after a Cancel while it was written, or from 0.05
    Bench w(L"tasks_list_again");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made);
    const auto temp = w.o.temp, net = temp + L"\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll", x = temp + L"\\WinSxS\\" + comp(L"other", 300) + L"\\x.dll", a = temp + L"\\WinSxS\\" + comp(L"a", 2000) + L"\\a.dll";
    int listings = 0;
    bool stop = true;
    w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Listing the files" && ++listings && stop) w.p.cancel = true; };
    fs::remove(net);
    w.add(twoParts());
    CHECK(w.build().end == BuildResult::End::Stopped && listings == 1);
    w.p.cancel = false;                                   // stopped again, now at the start
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Stopped && listings == 2 && r.temp == temp && w.asked.empty() && tempFolders(w.o.work).at(0).staged);
    w.p.cancel = false, stop = false;
    r = w.build();
    CHECK(listings > 2 && w.asked.size() == 1 && ::has(w.asked[0].more, "net.dll is missing") && hasNot(w.asked[0].more, L"x.dll"));
    listings = 0, w.asked.clear();
    fs::remove(x);
    r = w.build();
    CHECK(listings == 0 && w.asked.size() == 1 && ::has(w.asked[0].more, "net.dll is missing") && ::has(w.asked[0].more, "x.dll is missing"));
    putFile(net, "net"), putFile(x, "x");
    // 0.05 does not know the list
    { RepairSource s(temp, w.p); }
    const auto marker = temp + L"\\WinSxSForge.temp";
    auto data = readFile(marker);
    std::string text(data.begin(), data.end());
    const auto at = text.find("files=");
    CHECK(at != text.npos);
    if (at == text.npos) return;
    writeFlushed(marker, text.substr(0, at));
    w.asked.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && listings == 1 && w.asked.empty());
    fs::remove(a);
    r = w.build();
    CHECK(r.end == BuildResult::End::Stopped && listings == 1 && w.asked.size() == 1 && ::has(w.asked[0].more, "a.dll is missing"));
    // Made anew: only the list that comes with that
    w.o.fresh = temp, w.o.in = r.in, w.o.temp.clear(), w.o.updates.pop_back(), listings = 0;
    writeFlushed(marker, text.substr(0, at));
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.temp == temp && there(a) && listings == 2);                 // of the image, and after the update
}
TEST(tasks_load_says_what_a_half_folder_had) {            // a power cut while an update went in: the folder is made anew, and its other updates are gone
    Bench w(L"tasks_half_folder");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made && runStage(w.o.work, w.o.image, w.o.edition, w.p).lost.empty());
    { RepairSource s(w.o.temp, w.p); markStaged(s, false); }
    auto s = runStage(w.o.work, w.o.image, w.o.edition, w.p);
    CHECK(!s.reused && s.path == w.o.temp && s.in.empty() && s.lost.size() == 1 && s.lost[0].kb == L"KB300" && s.lost[0].file == patch());
    CHECK(runStage(w.o.work, w.o.image, w.o.edition, w.p).lost.empty());
}
TEST(tasks_only_what_was_on_the_list_counts_as_taken_off) {
    Bench w(L"tasks_twin");
    w.stage();
    const auto a = w.dir + L"\\a.cab", b = w.dir + L"\\b.cab";
    fs::copy_file(patch(), a);
    w.add(a);
    CHECK(w.build().end == BuildResult::End::Made);
    // The same update under another name
    fs::copy_file(a, b);
    w.o.updates.clear(), w.o.in.clear();
    w.add(b);
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in == std::vector<std::wstring>{b});
    // On no list, because its file was away when the folder was loaded
    w.o.updates.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in.empty() && r.remarks.size() == 1 && ::has(r.remarks[0], "KB300"));               // but it is in the WIM
    w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Checking the WIM") w.p.cancel = true; };
    r = w.build();
    CHECK(r.end == BuildResult::End::Stopped && r.remarks.size() == 1 && ::has(r.remarks[0], "KB300"));
}
TEST(tasks_another_program_is_in_the_way) {
    struct Quick { std::chrono::seconds old = RepairSource::moveFor; Quick() { RepairSource::moveFor = std::chrono::seconds(0); } ~Quick() { RepairSource::moveFor = old; } } quick;
    for (auto last : {Answer::Retry, Answer::No}) {
        Bench w(L"tasks_in_the_way");
        w.stage();
        w.add(patch());
        std::unique_ptr<Held> scanner;
        Fault f([&](const std::wstring& at) { if (at == L"extracted" && w.asked.empty()) scanner = std::make_unique<Held>(w.o.temp + L"\\_staging\\Windows\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll"); });
        w.reply = [&](const Question&) { scanner.reset(); return last; };
        auto r = w.build();
        CHECK(w.asked.size() == 1 && w.asked[0].retry && ::has(w.asked[0].main + w.asked[0].more, "forge_tests"));
        if (last == Answer::Retry) CHECK(r.end == BuildResult::End::Made && r.in.size() == 1 && r.remarks.empty() && there(w.o.temp + L"\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll"));
        else CHECK(r.end == BuildResult::End::Stopped && w.asked[0].goOn && r.temp == w.o.temp && !there(w.o.wim));     // nothing was moved yet
    }
}
TEST(tasks_folder_is_used_again_with_its_updates) {
    Bench w(L"tasks_reuse", makeImages(freshDir(L"tasks_reuse_image"), {{L"Professional", L"Windows 11 Pro", L"9", L"26300", L"100"}, {L"Enterprise", L"Windows 11 Enterprise", L"9", L"26300", L"100"}}, {{comp(L"microsoft-windows-ntdll", 100) + L"\\ntdll.dll", "x"}, {L"Manifests\\" + comp(L"microsoft-windows-ntdll", 100) + L".manifest", "x"}}));
    w.stage();
    const auto file = w.dir + L"\\windows11.0-kb300-x64.cab";
    fs::copy_file(patch(), file);
    w.add(file);
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in == std::vector<std::wstring>{file});
    {
        const auto pro = Wim(r.wim, w.p).description(1);
        for (auto part : {"install.wim", "Windows 11 26H2 Pro", "26300.100", "KB300", "WinSxSForge"}) CHECK(::has(pro, part));
        CHECK(hasNot(pro, L"\\") && hasNot(pro, L"left out"));
    }
    auto s = runStage(w.o.work, w.o.image, w.o.image.editions.at(1), w.p);     // Enterprise
    CHECK(s.path == w.o.temp && s.reused && s.in.size() == 1 && s.in[0].info.file == file && s.in[0].info.kb == L"KB300" && s.in[0].info.package == L"Package_for_DotNetRollup" && s.gone.empty());
    w.o.edition = w.o.image.editions.at(1);
    w.o.in = r.in;
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.empty() && r.remarks.empty() && ::has(Wim(r.wim, w.p).description(1), "Windows 11 26H2 Enterprise"));
    // Without a word from the window about the folder or its updates: they are named
    auto alone = w.o;
    w.o.temp.clear(), w.o.in.clear(), w.o.updates.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.temp == alone.temp && r.remarks.size() == 1 && ::has(r.remarks[0], "KB300"));
    // Its file is deleted: the update stays in the folder
    fs::remove(file);
    s = runStage(w.o.work, w.o.image, w.o.edition, w.p);
    CHECK(s.path == alone.temp && s.in.empty() && s.gone.size() == 1 && s.gone[0].kb == L"KB300" && s.gone[0].file == file);
    w.o = alone;                                          // it was deleted while it was on the list
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.empty() && r.remarks.empty() && r.in == std::vector<std::wstring>{file});
    w.o.updates.clear(), w.o.in.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in.empty() && there(alone.temp + L"\\WinSxS\\" + comp(L"net", 300)));
    // Taken off the list: the folder is made anew
    w.o.in = {file}, w.o.temp.clear(), w.o.fresh = alone.temp;
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.empty() && r.temp == alone.temp && r.in.empty() && !there(alone.temp + L"\\WinSxS\\" + comp(L"net", 300)));
}
TEST(tasks_update_that_was_taken_off_stays_off) {        // also when the build did not get as far as making the folder anew
    Bench w(L"tasks_taken_off");
    const auto file = w.dir + L"\\kb300.cab";
    fs::copy_file(patch(), file);
    w.add(file);
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.in.size() == 1);
    const auto temp = r.temp;
    w.o.fresh = temp, w.o.in = r.in, w.o.updates.clear();
    const auto wim = std::exchange(w.o.wim, temp + L"\\a.wim");                // refused
    r = w.build();
    CHECK(r.end == BuildResult::End::Failed && r.temp == temp && r.in == w.o.in);
    // An update whose file is gone cannot be put into the new folder
    fs::remove(file);
    w.o.wim = wim, w.o.in.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.temp == temp && r.in.empty() && r.remarks.size() == 1 && ::has(r.remarks[0], "KB300"));
}
TEST(tasks_stop_leaves_no_half_wim) {
    Bench w(L"tasks_stop");
    w.stage();
    putFile(w.o.wim, "old");
    w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Checking the WIM") w.p.cancel = true; };
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Stopped && w.noLeftovers() && readFile(w.o.wim).size() == 3 && !r.temp.empty() && !r.main.empty());
    CHECK(w.steps.back().first == stepsOf(w.o, 0).size() - 1);                 // checking the WIM is a step of its own
    w.p.cancel = false; w.p.step = {};
    CHECK(w.build().end == BuildResult::End::Made && readFile(w.o.wim).size() > 3);
}
TEST(tasks_an_update_after_the_wim) {                     // the folder has something then that no WIM has
    Bench w(L"tasks_after");
    w.stage();
    CHECK(w.build().end == BuildResult::End::Made && tempFolders(w.o.work).at(0).wimMade);
    w.add(patch());
    w.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Checking the WIM") w.p.cancel = true; };
    CHECK(w.build().end == BuildResult::End::Stopped);
    CHECK(History(w.o.temp).rows().size() == 2 && !tempFolders(w.o.work).at(0).wimMade);
    w.p.cancel = false; w.p.step = {};
    CHECK(w.build().end == BuildResult::End::Made && tempFolders(w.o.work).at(0).wimMade);
}
TEST(tasks_old_folders_go_first) {
    Bench a(L"tasks_old"), b(L"tasks_old_b", image3000());
    b.o.work = a.o.work;
    a.stage();
    a.o.old = {tempFolders(a.o.work).at(0)};              // its own: never deleted
    TempFolder foreign{a.o.work + L"\\mine", L"mine"};    // without the marker
    putFile(foreign.path + L"\\x", "x");
    a.o.old.push_back(foreign);
    auto r = a.build();
    CHECK(r.end == BuildResult::End::Made && there(a.o.temp) && there(foreign.path + L"\\x") && r.remarks.size() == 1 && ::has(r.remarks[0], "mine"));
}
TEST(tasks_errors_are_in_the_result) {
    Bench w(L"tasks_errors");
    w.stage();
    putFile(w.dir + L"\\WIM", "a file where the folder should be");
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Failed && !r.main.empty() && r.temp == w.o.temp);
    w.o.temp = w.o.work + L"\\gone";                      // deleted by hand meanwhile: not made anew as an empty one
    r = w.build();
    CHECK(r.end == BuildResult::End::Failed && !there(w.o.temp) && r.temp.empty());
}
TEST(tasks_copy) {
    auto dir = freshDir(L"tasks_copy");
    Progress p;
    std::vector<Question> asked;
    bool answer = false;
    auto ask = [&](const Question& q) { asked.push_back(q); return answer; };
    putFile(dir + L"\\a.wim", "new");
    CHECK(runCopy(dir + L"\\a.wim", dir + L"\\to", p, ask).file == dir + L"\\to\\a.wim" && asked.empty());
    putFile(dir + L"\\to\\a.wim", "older");
    CHECK(runCopy(dir + L"\\a.wim", dir + L"\\to", p, ask).refused && asked.size() == 1 && readFile(dir + L"\\to\\a.wim").size() == 5);
    answer = true;
    CHECK(!runCopy(dir + L"\\a.wim", dir + L"\\to", p, ask).refused && readFile(dir + L"\\to\\a.wim").size() == 3);
    asked.clear();
    CHECK_THROWS(runCopy(dir + L"\\a.wim", dir, p, ask)); // onto itself: refused without a question about replacing
    CHECK(asked.empty() && readFile(dir + L"\\a.wim").size() == 3);
    CHECK_THROWS(runCopy(dir + L"\\none.wim", dir + L"\\to", p, ask));
}
TEST(tasks_copy_where_everyone_can_write) {
    auto dir = freshDir(L"tasks_copy_open");
    Progress p;
    std::vector<Question> asked;
    Answer answer = false;
    auto ask = [&](const Question& q) { asked.push_back(q); return answer; };
    putFile(dir + L"\\a.wim", "new"); putFile(dir + L"\\to\\x", "x");
    CHECK(_wsystem((L"icacls \"" + dir + L"\\to\" /grant *S-1-1-0:(OI)(CI)M >nul").c_str()) == 0);
    CHECK(runCopy(dir + L"\\a.wim", dir + L"\\to", p, ask).refused && asked.size() == 1 && ::has(asked[0].main, "Everyone") && ::has(asked[0].more, "share") && !there(dir + L"\\to\\a.wim"));
    answer = true;
    CHECK(!runCopy(dir + L"\\a.wim", dir + L"\\to", p, ask).refused && asked.size() == 2 && there(dir + L"\\to\\a.wim"));
}
TEST(tasks_rename) {
    auto dir = freshDir(L"tasks_rename");
    putFile(dir + L"\\a.iso", "a"); putFile(dir + L"\\b.iso", "b");
    CHECK_THROWS(renameImage(dir + L"\\a.iso", dir + L"\\b.iso"));
    CHECK(readFile(dir + L"\\b.iso")[0] == 'b' && there(dir + L"\\a.iso"));
    renameImage(dir + L"\\a.iso", dir + L"\\A.iso");
    renameImage(dir + L"\\a.iso", dir + L"\\c.iso");
    CHECK(there(dir + L"\\c.iso") && !there(dir + L"\\a.iso"));
}
TEST(tasks_unused_downloads) {
    auto dir = freshDir(L"tasks_downloads");
    for (auto n : {L"my own.msu", L"old.msu", L"old.cab", L"used.msu", L"new.msu", L"old.txt", L"sub\\old.msu"}) { putFile(dir + L"\\" + n, "x"); if (std::wstring(n) != L"new.msu") age(dir + L"\\" + n, 40); }
    Settings settings(L"tasks_downloads");
    Progress p;
    std::string list;                                     // what this program has downloaded, and when it used it last
    for (auto n : {L"old.msu", L"old.cab", L"used.msu", L"new.msu", L"old.txt", L"sub\\old.msu", L"gone.msu"}) list += utf8(std::to_wstring(ago(std::wstring(n) == L"new.msu" ? 5 : 40)) + L"\t" + dir + L"\\" + n + L"\n");
    saveList(L"downloads.txt", list);
    CHECK(downloadsIn(dir).size() == 5);
    CHECK(dropDownloads(dir, 0, {}, p).empty() && dropDownloads(L"", 30, {}, p).empty() && dropDownloads(dir + L"\\none", 30, {}, p).empty() && there(dir + L"\\old.msu"));
    CHECK(dropDownloads(dir, 30, {dir + L"\\USED.msu"}, p).size() == 2);
    CHECK(!there(dir + L"\\old.msu") && !there(dir + L"\\old.cab") && there(dir + L"\\used.msu") && there(dir + L"\\new.msu") && there(dir + L"\\old.txt") && there(dir + L"\\my own.msu") && there(dir + L"\\sub\\old.msu"));
    CHECK(loadList(L"downloads.txt").find("gone.msu") == std::string::npos && loadList(L"downloads.txt").find("used.msu") != std::string::npos);
    // The list knows only what was downloaded, and counts from the last use, whatever the dates of the file say
    noteUpdates({dir + L"\\my own.msu", dir + L"\\USED.msu"}, false, p);
    CHECK(dropDownloads(dir, 30, {}, p).empty() && there(dir + L"\\my own.msu") && there(dir + L"\\used.msu"));
    noteUpdates({dir + L"\\my own.msu"}, true, p);
    CHECK(loadList(L"downloads.txt").find("my own.msu") != std::string::npos);
    for (auto n : {L"11.26100.x64\\old.msu", L"11.26100.x64\\deeper\\old.msu"}) putFile(dir + L"\\" + n, "x");
    saveList(L"downloads.txt", utf8(std::to_wstring(ago(40)) + L"\t" + dir + L"\\11.26100.x64\\old.msu\n" + std::to_wstring(ago(40)) + L"\t" + dir + L"\\11.26100.x64\\deeper\\old.msu\n"));
    CHECK(dropDownloads(dir, 30, {}, p).size() == 1 && !there(dir + L"\\11.26100.x64\\old.msu") && there(dir + L"\\11.26100.x64\\deeper\\old.msu"));
    putFile(settingsDir() + L"\\downloads.txt", "rubbish");
    CHECK(dropDownloads(dir, 1, {}, p).empty() && there(dir + L"\\used.msu"));
}
TEST(tasks_result_names_the_deleted_downloads) {
    Bench w(L"tasks_deleted");
    w.stage();
    putFile(w.o.downloads + L"\\a.msu", "x"); putFile(w.o.downloads + L"\\b.msu", "x");
    saveList(L"downloads.txt", utf8(std::to_wstring(ago(40)) + L"\t" + w.o.downloads + L"\\a.msu\n"));
    w.o.downloadDays = 30;
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && !there(w.o.downloads + L"\\a.msu") && there(w.o.downloads + L"\\b.msu") && r.remarks.size() == 1 && ::has(r.remarks[0], "a.msu"));
}
TEST(tasks_folder_that_cannot_be_read) {
    auto dir = freshDir(L"tasks_denied");
    putFile(dir + L"\\a.msu", "x"); putFile(dir + L"\\closed\\b.msu", "x"); putFile(dir + L"\\open\\c.msu", "x");
    CHECK(_wsystem((L"icacls \"" + dir + L"\\closed\" /deny *S-1-1-0:(RD) >nul").c_str()) == 0);
    Progress p;
    auto found = updatesUnder(dir, p);
    CHECK(_wsystem((L"icacls \"" + dir + L"\\closed\" /remove:d *S-1-1-0 >nul").c_str()) == 0);
    CHECK(found.files.size() == 2 && found.unread == std::vector<std::wstring>{dir + L"\\closed"});
    CHECK_THROWS(updatesUnder(dir + L"\\none", p));
}
TEST(tasks_wims_in_a_folder) {
    auto dir = freshDir(L"tasks_wims");
    putFile(dir + L"\\a.wim", "x"); putFile(dir + L"\\b.WIM", "xy"); putFile(dir + L"\\c.wim.tmp", "x"); age(dir + L"\\a.wim", 2);
    auto w = wimsIn(dir);
    CHECK(w.size() == 2 && w[0].path == dir + L"\\b.WIM" && w[0].bytes == 2 && wimsIn(dir + L"\\none").empty());
    CHECK(textOf(Drive{L"F:\\", L"REPAIR", 58ull << 30, 51ull << 30}) == L"F:  REPAIR (58 GB, 51 GB free)");
    CHECK(textOf(Drive{L"F:\\", L"REPAIR", 58ull << 30, 51ull << 30, 1, L"NTFS"}) == L"F:  REPAIR (NTFS, 58 GB, 51 GB free)");
    CHECK(textOf(Drive{L"E:\\", L"WINPE", 2ull << 30, 1ull << 30, 2, L"FAT32"}).find(L"FAT32") != std::wstring::npos);
    CHECK(textOf(Drive{L"E:\\", L"WINPE", 2ull << 30, 1ull << 30, 2, L"FAT32"}).find(L"4 GB") != std::wstring::npos);
    CHECK_NOTHROW(usbDrives());
}
TEST(tasks_copy_retires_older_same_branch_and_writes_winpe_script) {
    Bench w(L"tasks_retire");
    w.stage();
    // Make two real WinSxSForge WIMs of 26100 Pro (old and new) + one different branch (22621 Pro) + one different edition (26100 Home) + one foreign WIM
    auto dir = w.dir + L"\\share";
    auto makeWim = [&](const std::wstring& path, const std::wstring& desc, const std::wstring& imgName = kRepairImage) {
        auto src = freshDir(L"retire_src");
        putFile(src + L"\\x.txt", "data");
        captureWim(path, src, L"\\Windows\\WinSxS", imgName, desc, w.p);
    };
    const auto oldPro = dir + L"\\WinSxS_Win11-24H2_Pro_11-26.wim";
    const auto otherBranch = dir + L"\\WinSxS_Win11-23H2_Pro_11-26.wim";
    const auto otherEdition = dir + L"\\WinSxS_Win11-24H2_Home_11-26.wim";
    const auto enterprise = dir + L"\\WinSxS_Win11-24H2_Enterprise_11-26.wim";
    const auto newerThere = dir + L"\\WinSxS_Win11-24H2_Pro_01-27.wim";
    const auto foreign = dir + L"\\other.wim";
    const auto freshPro = w.dir + L"\\WinSxS_Win11-25H2_Pro_12-26.wim", other24 = dir + L"\\older24.wim", richer = dir + L"\\richer.wim", image = dir + L"\\image.wim";
    makeDirs(dir);
    // Still needed: another version of the same family, one with an update that the new one lacks, one of an older image
    makeWim(other24, L"Image: a.iso. Edition: Windows 11 24H2 Pro. Build: 26200.2000. Updates: none. Made by WinSxSForge 0.07.");
    makeWim(richer, L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: KB5043080, KB9. Made by WinSxSForge 0.07.");
    makeWim(image, L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.1000. Updates: none. Made by WinSxSForge 0.07.");
    makeWim(oldPro, L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: KB5043080. Made by WinSxSForge 0.07.");
    makeWim(otherBranch, L"Image: b.iso. Edition: Windows 11 23H2 Pro. Build: 22631.1000. Updates: none. Made by WinSxSForge 0.07.");
    makeWim(otherEdition, L"Image: c.iso. Edition: Windows 11 24H2 Home. Build: 26100.1000. Updates: none. Made by WinSxSForge 0.07.");
    makeWim(enterprise, L"Image: e.iso. Edition: Windows 11 25H2 Enterprise. Build: 26200.2000. Updates: none. Made by WinSxSForge 0.07.");
    makeWim(newerThere, L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: none. Made by WinSxSForge 0.08.");
    makeWim(foreign, L"Custom WIM", L"Windows 11 Pro");
    makeWim(freshPro, L"Image: d.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: KB5043080. Made by WinSxSForge 0.08.");
    auto aged = [](const std::wstring& path, int days) {
        HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME t;
        GetSystemTimeAsFileTime(&t);
        const uint64_t at = (((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime) - (int64_t)days * 864'000'000'000;
        t = {(DWORD)at, (DWORD)(at >> 32)};
        SetFileTime(h, nullptr, nullptr, &t);
        CloseHandle(h);
    };
    for (auto& f : {other24, richer, image, oldPro, otherBranch, otherEdition, enterprise, foreign}) aged(f, 30);
    aged(newerThere, -30);
    // Write a matching list beside oldPro
    auto oldList = listFrom(L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: KB5043080. Made by WinSxSForge 0.07.").value();
    oldList.id = Wim(oldPro, w.p).guid();
    writeList(listPath(oldPro), listText(oldList, oldPro));
    std::vector<Question> asked;
    auto askYes = [&](const Question& q) { asked.push_back(q); return true; };
    auto res = runCopy(freshPro, dir, w.p, askYes, true, {}, true, true);
    CHECK(!res.refused && there(dir + L"\\WinSxS_Win11-25H2_Pro_12-26.wim") && there(dir + L"\\WinSxS_Win11-25H2_Pro_12-26.txt"));
    CHECK(asked.size() == 1 && ::has(asked[0].more, "WinSxS_Win11-24H2_Pro_11-26.wim"));
    CHECK(!there(oldPro) && !there(listPath(oldPro)) && res.retired.size() == 1);
    CHECK(::has(asked[0].more, "for good") || ::has(asked[0].more, "Recycle Bin"));
    CHECK(there(otherBranch) && there(otherEdition) && there(foreign));
    CHECK(there(other24) && there(richer) && there(image) && ::has(res.remark, "richer.wim stays: it has KB9") && ::has(res.remark, "image.wim stays"));
    CHECK(there(enterprise));                             // one WIM for each edition
    CHECK(there(newerThere));                             // only older ones go
    CHECK(!res.script.empty() && there(dir + L"\\Repair-OfflineWinPE.ps1"));
    // Locked older WIM: copy still succeeds and reports a remark
    const auto lockedOld = dir + L"\\WinSxS_Win11-25H2_Pro_12-26.wim";
    const auto newerPro = w.dir + L"\\WinSxS_Win11-25H2_Pro_01-27.wim";
    makeWim(newerPro, L"Image: e.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: KB5043080. Made by WinSxSForge 0.08.");
    aged(lockedOld, 10);
    HANDLE hold = CreateFileW(lockedOld.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    auto res2 = runCopy(newerPro, dir, w.p, askYes, false, {}, true, false);
    CloseHandle(hold);
    CHECK(!res2.refused && there(dir + L"\\WinSxS_Win11-25H2_Pro_01-27.wim") && there(lockedOld) && !res2.remark.empty());
    // No keeps the older one, and the copy is made all the same
    DeleteFileW((dir + L"\\WinSxS_Win11-25H2_Pro_01-27.wim").c_str());
    auto res3 = runCopy(newerPro, dir, w.p, [](const Question&) { return false; }, false, {}, true, false);
    CHECK(!res3.refused && there(dir + L"\\WinSxS_Win11-25H2_Pro_01-27.wim") && there(lockedOld) && res3.retired.empty());
    // With a Recycle Bin they go there
    DeleteFileW((dir + L"\\WinSxS_Win11-25H2_Pro_01-27.wim").c_str());
    std::vector<std::wstring> binned;
    asked.clear();
    auto res4 = runCopy(newerPro, dir, w.p, askYes, false, {}, true, false, [&](const std::wstring& f) { binned.push_back(f); return !!DeleteFileW(f.c_str()); });
    CHECK(res4.retired.size() == 1 && binned.size() == 2 && binned[0] == lockedOld && asked.size() == 1 && ::has(asked[0].more, "Recycle Bin"));
}
TEST(tasks_copy_retire_says_the_truth) {
    Bench w(L"tasks_retire2");
    w.stage();
    const auto dir = w.dir + L"\\there", old = dir + L"\\old.wim", now = w.dir + L"\\now.wim", text = std::wstring(L"Image: a.iso. Edition: Windows 11 25H2 Pro. Build: 26200.2000. Updates: none. Made by WinSxSForge 0.08.");
    makeDirs(dir);
    auto src = freshDir(L"retire_src2");
    putFile(src + L"\\x.txt", "data");
    auto again = [&] {
        DeleteFileW((dir + L"\\now.wim").c_str());
        captureWim(old, src, L"\\Windows\\WinSxS", kRepairImage, text, w.p);
        const FILETIME t{0, 0x01D00000};                   // 2014
        HANDLE h = CreateFileW(old.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        SetFileTime(h, nullptr, nullptr, &t);
        CloseHandle(h);
        auto list = listFrom(text).value();
        list.id = Wim(old, w.p).guid();
        writeList(listPath(old), listText(list, old));
    };
    captureWim(now, src, L"\\Windows\\WinSxS", kRepairImage, text, w.p);
    auto yes = [](const Question&) { return true; };
    again();                                              // its list stays, it does not
    auto a = runCopy(now, dir, w.p, yes, false, {}, true, false, [](const std::wstring& f) -> bool { if (f.ends_with(L".txt")) throw Cancelled{}; return !!DeleteFileW(f.c_str()); });
    CHECK(a.retired.size() == 1 && ::has(a.remark, "was removed, but not its list"));
    again();                                              // no room in the Recycle Bin
    auto b = runCopy(now, dir, w.p, yes, false, {}, true, false, [](const std::wstring& f) { DeleteFileW(f.c_str()); return false; });
    CHECK(b.retired.size() == 1 && ::has(b.remark, "for good"));
    again();                                              // the drive is gone after the copy
    auto c = runCopy(now, dir, w.p, yes, false, [&] { if (present(dir + L"\\now.wim")) throw Error("The drive is gone."); }, true, false, [](const std::wstring&) { return true; });
    CHECK(c.retired.empty() && there(old) && ::has(c.remark, "was not removed"));
    again();                                              // Stop once the WIM is copied
    Progress p;
    auto d = runCopy(now, dir, p, yes, false, [&] { if (present(dir + L"\\now.wim")) p.cancel = true; }, true, true, [](const std::wstring& f) { return !!DeleteFileW(f.c_str()); });
    CHECK(d.retired.empty() && there(old) && ::has(d.remark, "was not removed"));
}
TEST(tasks_sxs_and_dynamic_checkpoints) {
    Settings settings(L"tasks_sxs_cp");
    auto dir = freshDir(L"tasks_sxs");
    putFile(dir + L"\\microsoft-windows-netfx3-ondemand-package~31bf3856ad364e35~amd64~~.cab", "netfx3");
    putFile(dir + L"\\microsoft-windows-netfx3-ondemand-package~31bf3856ad364e35~amd64~de-de~.cab", "de");
    putFile(dir + L"\\other.cab", "other");
    auto found = sxsNetFx3In(dir);
    CHECK(found.size() == 1 && fileOf(found[0]).find(L"~~.cab") != std::wstring::npos);
    Progress p;
    CHECK(!isKnownCheckpoint(L"KB5999999"));
    noteCheckpoint(L"windows11.0-kb5999999-x64_abc.msu", p);
    CHECK(isKnownCheckpoint(L"KB5999999") && isKnownCheckpoint(L"D:\\dl\\windows11.0-kb5999999-x64_abc.msu"));
    UpdateInfo u; u.kb = L"KB5999999", u.file = L"D:\\dl\\windows11.0-kb5999999-x64_abc.msu";
    CHECK(!whyNotDeleted(u, {}, {}).empty());
    // KB5043080 on the list does not stand for another checkpoint
    UpdateRow first; first.info.kb = kCheckpointKb, first.info.file = L"D:\\mine.msu";
    CHECK(notListed({u.file}, {first}).size() == 1);
    UpdateRow same; same.info = u, same.info.file = L"D:\\mine2.msu";
    CHECK(notListed({u.file}, {same}).empty());
}

TEST(tasks_wim_never_goes_into_a_temporary_folder) {      // it would be deleted with it
    Bench w(L"tasks_inside");
    const auto comes = w.o.work + L"\\11.26100.x64";
    auto refused = [&](const std::wstring& file) { w.o.wim = file; auto r = w.build(); return r.end == BuildResult::End::Failed && ::has(r.main, "temporary folder") && !there(file); };
    CHECK(refused(comes + L"\\a.wim") && !there(comes)); // before it is staged
    w.stage();
    CHECK(w.o.temp == comes && refused(comes + L"\\a.wim") && refused(comes + L"\\new\\sub\\a.wim") && !there(comes + L"\\new"));
    CHECK(_wsystem((L"mklink /J \"" + w.dir + L"\\link\" \"" + comes + L"\\WinSxS\" >nul").c_str()) == 0);
    CHECK(refused(w.dir + L"\\link\\a.wim") && refused(w.dir + L"\\link\\new\\a.wim"));
    putFile(w.dir + L"\\made.wim", "x");
    auto copy = [&](const std::wstring& to) { return message([&] { runCopy(w.dir + L"\\made.wim", to, w.p, [](auto&) { return true; }); }); };
    CHECK(::has(copy(comes + L"\\new"), "temporary folder") && ::has(copy(w.dir + L"\\link"), "temporary folder") && !there(comes + L"\\new") && !there(comes + L"\\WinSxS\\made.wim"));
    w.o.wim = w.o.work + L"\\a.wim";                      // beside them is well
    CHECK(w.build().end == BuildResult::End::Made && copy(w.o.work) == "(no Error)");
    fs::remove(w.dir + L"\\link");
}
TEST(tasks_half_an_update_makes_no_wim) {
    Bench w(L"tasks_half");
    w.stage();
    w.add(patch());
    w.answer = true;
    BuildResult r;
    { Fault f([](const std::wstring& at) { if (at == L"moving") throw Error("disk trouble"); }); r = w.build(); }
    CHECK(r.end == BuildResult::End::Failed && w.asked.empty() && !there(w.o.wim) && r.temp.empty() && r.in.empty() && ::has(r.main, "disk trouble") && ::has(r.main, "staged again"));
    CHECK(tempFolders(w.o.work).size() == 1 && !tempFolders(w.o.work)[0].staged);
    w.o.updates.clear();
    w.stage();                                            // and a later Load does not take it as it is
    CHECK(!there(w.o.temp + L"\\WinSxS\\" + comp(L"net", 300)) && w.asked.empty() && tempFolders(w.o.work).at(0).staged);
}
TEST(tasks_what_a_new_folder_loses_is_named) {           // after an update stopped halfway the window does not know the folder any more
    for (bool stop : {false, true}) {
        Bench w(L"tasks_lost");
        const auto file = w.dir + L"\\kb300.cab";
        fs::copy_file(patch(), file);
        w.stage();
        w.add(file);
        CHECK(w.build().end == BuildResult::End::Made);
        fs::remove(file);
        w.o.updates.clear();
        w.add(twoParts());
        { Fault f([](const std::wstring& at) { if (at == L"moving") throw Error("disk trouble"); }); CHECK(w.build().temp.empty()); }
        w.o.temp.clear();
        BuildResult r;
        { Fault f([&](const std::wstring& at) { if (stop && at == L"temp-marked") w.p.cancel = true; }); r = w.build(); }
        CHECK(r.end == (stop ? BuildResult::End::Stopped : BuildResult::End::Made) && r.remarks.size() == 1 && ::has(r.remarks.empty() ? L"" : r.remarks[0], "KB300") && r.temp.empty() == stop);
        w.p.cancel = false;
    }
    // Also one whose file is there
    Bench w(L"tasks_lost_file");
    w.stage();
    w.add(patch());
    auto r = w.build();
    w.o.fresh = r.temp, w.o.temp.clear(), w.o.updates.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.remarks.size() == 1 && ::has(r.remarks.empty() ? L"" : r.remarks[0], "KB300"));
}
TEST(tasks_checkpoint_is_known_after_a_build) {
    Bench w(L"tasks_has_checkpoint");
    w.stage();
    const auto file = w.dir + L"\\c.cab";
    fs::copy_file(checkpoint(), file);
    w.add(file);
    auto r = w.build();
    CHECK(r.checkpoint);
    fs::remove(file);
    w.o.updates.clear();
    CHECK(w.build().checkpoint);                          // on no list, and still in
    w.o.fresh = r.temp, w.o.temp.clear();
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && !r.checkpoint);
}
TEST(tasks_folder_is_whole_until_the_first_move) {        // hours of unpacking must not cost it
    Bench w(L"tasks_until_move");
    w.stage();
    w.add(patch());
    std::map<std::wstring, bool> whole;
    { Fault f([&](const std::wstring& at) { if (at == L"space" || at == L"extracted" || at == L"moving") whole[at] = tempFolders(w.o.work).at(0).staged; }); CHECK(w.build().end == BuildResult::End::Made); }
    CHECK(whole[L"space"] && whole[L"extracted"] && !whole[L"moving"] && tempFolders(w.o.work).at(0).staged);
}
TEST(tasks_an_update_in_the_folder_whose_file_goes) {     // while the question about it is open
    Bench w(L"tasks_goes");
    const auto file = w.dir + L"\\kb300.cab";
    fs::copy_file(patch(), file);
    w.stage();
    w.add(file);
    CHECK(w.build().end == BuildResult::End::Made);
    putFile(file, "rubbish");
    w.reply = [&](const Question&) { fs::remove(file); return w.asked.size() > 1 ? Answer::No : Answer::Retry; };
    const auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && w.asked.size() == 1 && r.remarks.empty() && r.in.size() == 1);
}
TEST(tasks_what_is_in_the_folder_is_not_forgotten) {
    Bench w(L"tasks_in");
    w.stage();
    w.add(patch());
    auto r = w.build();
    CHECK(r.in.size() == 1);
    w.o.in = r.in;                                        // as the window keeps it
    BuildResult stopped;
    {
        RepairSource other(w.o.temp, w.p);                // so the next one waits for it, until it is stopped
        std::jthread stop([&] { std::this_thread::sleep_for(std::chrono::seconds(1)); w.p.cancel = true; });
        stopped = w.build();
        w.p.cancel = false;
    }
    CHECK(stopped.end == BuildResult::End::Stopped && (stopped.temp.empty() || !stopped.in.empty()));
}
TEST(tasks_another_image_gets_a_folder_of_its_own) {
    Bench a(L"tasks_other"), b(L"tasks_other_b", image3000());
    a.stage();
    a.add(patch());
    a.build();
    b.o.work = a.o.work;
    b.stage();
    CHECK(b.o.temp == a.o.temp + L"_25H2_Pro" && there(a.o.temp + L"\\WinSxS\\" + comp(L"net", 300)));
    b.o.temp.clear();
    CHECK(b.build().end == BuildResult::End::Made && b.asked.empty() && there(a.o.temp + L"\\WinSxS\\" + comp(L"net", 300)));
    // Or the user deletes the old one first
    const auto third = readRow({image4000()}, a.p).file;
    CHECK_THROWS(runStage(a.o.work, third, readRow({image3000()}, a.p).file.editions.at(0), a.p, {L"", a.o.temp}));          // it cannot be loaded, so nothing goes
    CHECK(there(a.o.temp + L"\\WinSxS\\" + comp(L"net", 300)));
    CHECK(runStage(a.o.work, third, third.editions.at(0), a.p, {L"", a.o.temp}).path == a.o.temp && !there(a.o.temp + L"\\WinSxS\\" + comp(L"net", 300)) && tempFolders(a.o.work).size() == 2);
}
TEST(tasks_a_damaged_list_is_staged_again) {
    Bench w(L"tasks_damaged");
    w.stage();
    putFile(w.o.temp + L"\\builds.csv", "rub");
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Failed && r.temp.empty());
    w.stage();
    CHECK(w.asked.empty() && tempFolders(w.o.work).at(0).staged);
}
TEST(tasks_target_is_checked_first) {
    Bench w(L"tasks_target");
    putFile(w.dir + L"\\WIM", "a file where the folder should be");
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Failed && tempFolders(w.o.work).empty());
    w.o.wim = w.dir + L"\\there.wim";
    putFile(w.o.wim, "old");
    {
        Held reader(w.o.wim);
        r = w.build();
        CHECK(r.end == BuildResult::End::Failed && ::has(r.main, "in use") && tempFolders(w.o.work).empty() && readFile(w.o.wim).size() == 3);
    }
    CHECK(w.steps.size() == 2 && w.steps[0] == std::pair(stepsOf(w.o, 0).size() - 2, StepState::Failed));       // the step that it is about
}
TEST(tasks_wim_that_cannot_be_replaced_at_the_end) {
    Bench w(L"tasks_late");
    w.stage();
    putFile(w.o.wim, "old");
    std::unique_ptr<Held> reader;                         // a PC begins to read the old one while the new one is made
    Fault f([&](const std::wstring& at) { if (at == L"wim-verified") reader = std::make_unique<Held>(w.o.wim); });
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && r.wim == w.dir + L"\\WIM\\a (2).wim" && there(r.wim) && r.bytes > 3 && readFile(w.o.wim).size() == 3 && r.remarks.size() == 1 && ::has(r.remarks[0], "a (2).wim"));
}
TEST(tasks_files_of_the_user_beside_the_wim) {
    Bench w(L"tasks_beside");
    w.stage();
    putFile(w.o.wim + L".tmp", "mine");
    CHECK(w.build().end == BuildResult::End::Made && readFile(w.o.wim + L".tmp") == bytes("mine"));
    putFile(w.dir + L"\\to\\a.wim.tmp", "mine");
    runCopy(w.o.wim, w.dir + L"\\to", w.p, [](auto&) { return true; });
    CHECK(there(w.dir + L"\\to\\a.wim") && readFile(w.dir + L"\\to\\a.wim.tmp") == bytes("mine"));
}
TEST(tasks_what_a_crash_left_goes) {
    Bench w(L"tasks_crash");
    w.stage();
    putFile(w.dir + L"\\WIM\\last month.wim.forge-tmp", "x"); putFile(w.dir + L"\\WIM\\in work.wim.forge-tmp", "x"); putFile(w.dir + L"\\WIM\\mine.wim", "x");
    Held other(w.dir + L"\\WIM\\in work.wim.forge-tmp");
    CHECK(w.build().end == BuildResult::End::Made && !there(w.dir + L"\\WIM\\last month.wim.forge-tmp") && there(w.dir + L"\\WIM\\in work.wim.forge-tmp") && there(w.dir + L"\\WIM\\mine.wim"));
}
TEST(tasks_copy_deletes_what_a_crash_left) {
    Bench w(L"tasks_copy_crash");
    const auto to = w.dir + L"\\to\\";
    putFile(w.dir + L"\\made.wim", "wim");
    for (auto name : {L"last month.wim.forge-tmp", L"in work.wim.forge-tmp", L"mine.wim", L"mine.forge-tmp", L"mine.wim.tmp", L"mine.wim.forge-tmp.txt"}) putFile(to + name, "x");
    fs::create_directories(to + L"folder.wim.forge-tmp");
    Held other(to + L"in work.wim.forge-tmp");            // of another copy that is running
    runCopy(w.dir + L"\\made.wim", w.dir + L"\\to", w.p, [](auto&) { return true; });
    CHECK(!there(to + L"last month.wim.forge-tmp") && there(to + L"in work.wim.forge-tmp") && there(to + L"made.wim") && there(to + L"folder.wim.forge-tmp"));
    for (auto name : {L"mine.wim", L"mine.forge-tmp", L"mine.wim.tmp", L"mine.wim.forge-tmp.txt"}) CHECK(there(to + name));
}
TEST(tasks_file_that_appears_is_not_replaced) {
    Bench w(L"tasks_appears");
    w.stage();
    w.o.replace = false;
    BuildResult r;
    { Fault f([&](const std::wstring& at) { if (at == L"wim-verified") putFile(w.o.wim, "theirs"); }); r = w.build(); }
    CHECK(r.end == BuildResult::End::Made && r.wim.ends_with(L"\\a (2).wim") && there(r.wim) && readFile(w.o.wim) == bytes("theirs") && r.remarks.size() == 1);
    auto to = w.dir + L"\\to";
    { Fault f([&](const std::wstring& at) { if (at == L"copied") putFile(to + L"\\a (2).wim", "theirs"); }); CHECK(message([&] { runCopy(r.wim, to, w.p, [](auto&) { return true; }); }) != "(no Error)"); }
    CHECK(readFile(to + L"\\a (2).wim") == bytes("theirs"));
    w.asked.clear();
    r = w.build();                                        // it is there before the work begins: asks
    CHECK(r.end == BuildResult::End::Stopped && w.asked.size() == 1 && readFile(w.o.wim) == bytes("theirs"));
}
TEST(tasks_remarks_stay) {
    Bench w(L"tasks_remarks");
    w.stage();
    UpdateInfo u; u.file = w.dir + L"\\bad.cab"; u.kb = L"KB9";
    putFile(u.file, "rubbish");
    w.o.updates = {u};
    auto r = w.build();                                   // No
    CHECK(r.end == BuildResult::End::Stopped && r.remarks.size() == 1 && ::has(r.remarks[0], "KB9") && hasNot(r.remarks[0], L"WIM"));
    w.answer = true;
    { Fault f([](const std::wstring& at) { if (at == L"wim-written") throw Error("stop"); }); r = w.build(); }
    CHECK(r.end == BuildResult::End::Failed && r.remarks.size() == 1);
}
TEST(tasks_old_folder_that_was_used_meanwhile) {
    Bench w(L"tasks_used");
    w.stage();
    const auto twin = w.o.work + L"\\WinSxS_old";
    fs::copy(w.o.temp, twin, fs::copy_options::recursive);
    for (auto& t : tempFolders(w.o.work)) if (t.path == twin) w.o.old = {t};
    w.o.old.at(0).used -= 40 * 864000000000ll;            // so it was when the window looked
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && there(twin + L"\\WinSxS") && r.remarks.size() == 1 && ::has(r.remarks[0], "WinSxS_old"));
    for (auto& t : tempFolders(w.o.work)) if (t.path == twin) w.o.old = {t};
    CHECK(w.build().end == BuildResult::End::Made && !there(twin));
}
TEST(tasks_speed) {
    Speed s;
    CHECK(s.at(1000, 0) == 0 && s.at(1100, 500) == 0);    // too short to say anything
    CHECK(s.at(2000, 5'000'000) == 5'000'000);
    CHECK(s.at(3000, 10'000'000) == 5'000'000 && s.at(4000, 10'000'000) == 3'333'333);
    CHECK(s.at(7000, 10'000'000) == 0);                   // only the last 3 seconds count
    CHECK(s.at(7100, 0) == 0);                            // the next file begins
}
TEST(tasks_text_of_a_bar) {
    auto text = [](RowProgress p) { auto b = barText(p); return b.first + L"|" + b.second; };
    CHECK(text({}) == L"Waiting|");
    CHECK(text({Stage::Downloading, 450, 1000, 12'582'912}) == L"12.0 MB/s|45 %" && text({Stage::Downloading, 5, 0}) == L"Downloading|");
    CHECK(text({Stage::Downloading, 999, 1000, 1}) == L"0.0 MB/s|99 %");       // 100 only when it is done
    CHECK(text({Stage::Verifying, 1000, 1000}) == L"Verifying|100 %" && text({Stage::Failed, 1, 2, 3, L"why"}) == L"why|");
}
TEST(tasks_verified_is_remembered) {
    auto dir = freshDir(L"tasks_verified"), a = dir + L"\\a-x64.msu", b = dir + L"\\B.cab";
    Settings settings(L"tasks_verified");
    Progress p;
    putFile(a, "abc"); putFile(b, "x"); putFile(dir + L"\\c.txt", "x"); putFile(dir + L"\\sub\\d.msu", "x");
    auto state = [&](const std::wstring& file) { for (auto& f : downloadsIn(dir)) if (f.path == file) return f.verified ? 1 : 0; return -1; };
    CHECK(downloadsIn(dir).size() == 2 && state(a) == 0 && downloadsIn(dir + L"\\none").empty());
    noteVerified(a, true, p); noteVerified(b, true, p);
    CHECK(state(a) == 1 && state(b) == 1);
    noteVerified(b, false, p);
    CHECK(state(a) == 1 && state(b) == 0);
    age(a, 3);
    CHECK(state(a) == 0);                                 // written since
    noteVerified(a, true, p);
    const auto text = loadList(L"verified.txt");
    putFile(a, "abcd"); age(a, 3);
    CHECK(state(a) == 0);
    putFile(settingsDir() + L"\\verified.txt", "rubbish\n\t\t\n1\n");
    CHECK(state(a) == 0);
    noteVerified(dir + L"\\gone.msu", true, p);
    CHECK(loadList(L"verified.txt").find("gone") == std::string::npos);
}
TEST(tasks_duplicates) {
    auto dir = freshDir(L"tasks_twice");
    Progress p;
    for (auto n : {L"kb1-x64 (1).msu", L"kb1-x64.msu", L"kb1-x64 - Copy.msu"}) putFile(dir + L"\\" + n, "same");
    putFile(dir + L"\\kb2-x64.msu", "diff"); putFile(dir + L"\\kb3.msu", "longer"); putFile(dir + L"\\same.txt", "same"); putFile(dir + L"\\sub\\kb1-x64.msu", "same");
    CHECK((duplicatesIn(dir, {}, p) == std::vector<std::wstring>{dir + L"\\kb1-x64 (1).msu", dir + L"\\kb1-x64 - Copy.msu"}));
    CHECK((duplicatesIn(dir, {dir + L"\\KB1-x64 (1).msu"}, p) == std::vector<std::wstring>{dir + L"\\kb1-x64 - Copy.msu", dir + L"\\kb1-x64.msu"}));
    CHECK((duplicatesIn(dir, {dir + L"\\kb1-x64 (1).msu", dir + L"\\kb1-x64.msu"}, p) == std::vector<std::wstring>{dir + L"\\kb1-x64 - Copy.msu"}));       // each on the list stays
    const auto real = L"kb4-x64_ec424eeaad54167700c09cf52e3b9eda1311eb41.msu";   // the name of the catalog says what it is
    putFile(dir + L"\\kb4.msu", "a third one"); putFile(dir + L"\\" + real, "a third one");
    CHECK(std::ranges::count(duplicatesIn(dir, {}, p), dir + L"\\kb4.msu") == 1 && std::ranges::count(duplicatesIn(dir, {}, p), dir + L"\\" + real) == 0);
    p.cancel = true;
    CHECK_THROWS_AS(duplicatesIn(dir, {}, p), Cancelled);
}

namespace {

// Stands in for the catalog and the internet. The files of KB<n> are shared.msu and kb<n>-x64.msu
struct Net {
    std::mutex lock; std::multiset<std::wstring> got; int now = 0, most = 0; std::function<void(const CatalogFile&, Progress&)> during;
    Downloader downloader() {
        return {[](const CatalogEntry& e, Progress&) { std::wstring kb = e.kb; std::ranges::transform(kb, kb.begin(), towlower);
                    return std::vector<CatalogFile>{{L"u", L"shared.msu", sha256(std::span((const uint8_t*)"shared.msu", 10)), ""}, {L"u", kb + L"-x64.msu", hashOf(kb + L"-x64.msu"), ""}}; },
                [this](const CatalogFile& f, const std::wstring& dir, Progress& p) {
                    { std::lock_guard l(lock); got.insert(f.name); most = std::max(most, ++now); }
                    struct End { Net& n; ~End() { std::lock_guard l(n.lock); n.now--; } } end{*this};
                    p.step(f.name, 5, 10);
                    if (during) during(f, p);
                    putFile(dir + L"\\" + f.name, utf8(f.name));
                    return dir + L"\\" + f.name;
                }};
    }
    static std::string hashOf(const std::wstring& name) { auto s = utf8(name); return sha256(std::span((const uint8_t*)s.data(), s.size())); }
};
Wanted wanted(const wchar_t* kb, const std::wstring& path = L"") { CatalogEntry e{}; e.kb = kb; e.size = 100; return {e, path}; }

}

TEST(tasks_fetch) {
    auto dir = freshDir(L"tasks_fetch");
    Settings settings(L"tasks_fetch");
    Progress p; Board board; Net net;
    net.during = [](auto&, auto&) { Sleep(200); };          // longer than the lists take to write, so that several run at the same time
    std::vector<Wanted> all;
    for (auto kb : {L"KB1", L"KB2", L"KB3", L"KB4", L"KB5"}) all.push_back(wanted(kb));
    auto r = fetchRows(all, dir, Fetch::Get, board, p, net.downloader());
    CHECK(r.size() == 5 && r[1].files == (std::vector<std::wstring>{dir + L"\\shared.msu", dir + L"\\kb2-x64.msu"}) && r[1].why.empty());
    CHECK(net.got.count(L"shared.msu") == 1 && net.got.size() == 6 && net.most <= 3 && net.most > 1);
    CHECK(board.all().size() == 5 && board.all().at(L"KB3").stage == Stage::Done);
    CHECK(std::ranges::all_of(downloadsIn(dir), &OnDisk::verified) && loadList(L"downloads.txt").find("kb5-x64.msu") != std::string::npos);
    net.got.clear();
    CHECK(fetchRows(all, dir, Fetch::Get, board, p, net.downloader())[4].files.size() == 2 && net.got.empty());       // nothing is read or fetched again
    putFile(dir + L"\\kb1-x64.msu", "damaged");
    r = fetchRows({wanted(L"KB1", dir + L"\\kb1-x64.msu"), wanted(L"KB2", dir + L"\\kb2-x64.msu")}, dir, Fetch::Check, board, p, net.downloader());
    CHECK(r[0].damaged && !r[0].why.empty() && there(dir + L"\\kb1-x64.msu") && !r[1].damaged && r[1].why.empty() && net.got.empty());
    CHECK(board.all().at(L"KB1").stage == Stage::Failed);
    putFile(dir + L"\\kb9-x64 (1).msu", "kb9-x64.msu");   // right, but with a name of its own
    r = fetchRows({wanted(L"KB9", dir + L"\\kb9-x64 (1).msu")}, dir, Fetch::Get, board, p, net.downloader());
    CHECK(r[0].files.back() == dir + L"\\kb9-x64 (1).msu" && net.got.empty());
    putFile(dir + L"\\kb8-x64 (1).msu", "wrong");
    r = fetchRows({wanted(L"KB8", dir + L"\\kb8-x64 (1).msu")}, dir, Fetch::Get, board, p, net.downloader());
    CHECK(r[0].files.back() == dir + L"\\kb8-x64.msu" && net.got.size() == 1 && there(dir + L"\\kb8-x64 (1).msu"));
}
TEST(tasks_fetch_into_a_folder_for_the_family) {           // and uses what is in the folder around it, as 0.02 left it
    auto root = freshDir(L"tasks_family"); const auto dir = root + L"\\11.26100.x64";
    Settings settings(L"tasks_family");
    Progress p; Board board; Net net;
    putFile(root + L"\\shared.msu", "shared.msu"); putFile(root + L"\\kb1-x64.msu", "kb1-x64.msu"); putFile(root + L"\\kb3-x64.msu", "damaged");
    CHECK(downloadsIn({dir, root}).size() == 3);
    auto r = fetchRows({wanted(L"KB1", root + L"\\kb1-x64.msu"), wanted(L"KB2"), wanted(L"KB3", root + L"\\kb3-x64.msu")}, {dir, root}, Fetch::Get, board, p, net.downloader());
    CHECK(r[0].files == (std::vector<std::wstring>{root + L"\\shared.msu", root + L"\\kb1-x64.msu"}) && r[1].files == (std::vector<std::wstring>{root + L"\\shared.msu", dir + L"\\kb2-x64.msu"}));
    CHECK(r[2].files.back() == dir + L"\\kb3-x64.msu" && there(root + L"\\kb3-x64.msu"));
    CHECK((net.got == std::multiset<std::wstring>{L"kb2-x64.msu", L"kb3-x64.msu"}));
    CHECK(downloadsIn({dir, root}).size() == 5 && downloadsIn({dir, root})[0].path.starts_with(dir));
    CHECK(loadList(L"downloads.txt").find("shared.msu") == std::string::npos);         // it was there: the user's
    putFile(root + L"\\kb2-x64.msu", "kb2-x64.msu");
    CHECK((duplicatesIn({dir, root}, {}, p) == std::vector<std::wstring>{root + L"\\kb2-x64.msu"}));       // the one in the folder of the family stays
    putFile(root + L"\\shared.msu", "damaged"); net.got.clear();
    r = fetchRows({wanted(L"KB2")}, {dir, root}, Fetch::Get, board, p, net.downloader());
    CHECK(r[0].files.front() == dir + L"\\shared.msu" && net.got.count(L"shared.msu") == 1);
}
TEST(tasks_fetch_uses_any_good_copy) {                    // a damaged one with the same name must not hide it
    auto root = freshDir(L"tasks_copies"); const auto dir = root + L"\\11.26100.x64";
    Settings settings(L"tasks_copies");
    Progress p; Board board; Net net;
    for (auto n : {L"shared.msu", L"kb1-x64.msu"}) putFile(root + L"\\" + n, utf8(n)), putFile(dir + L"\\" + n, "damaged");
    putFile(root + L"\\kb2-x64 (1).msu", "damaged"); putFile(root + L"\\kb2-x64.msu", "kb2-x64.msu");
    auto r = fetchRows({wanted(L"KB1", root + L"\\kb1-x64.msu"), wanted(L"KB2", root + L"\\kb2-x64 (1).msu")}, {dir, root}, Fetch::Get, board, p, net.downloader());
    CHECK(net.got.empty() && r[0].files == (std::vector<std::wstring>{root + L"\\shared.msu", root + L"\\kb1-x64.msu"}) && r[1].files.back() == root + L"\\kb2-x64.msu");
    putFile(dir + L"\\kb3-x64.msu", "kb3-x64.msu"); putFile(root + L"\\kb3-x64.msu", "kb3-x64.msu");
    Held open(dir + L"\\kb3-x64.msu", 0);                 // cannot be read now
    r = fetchRows({wanted(L"KB3", dir + L"\\kb3-x64.msu")}, {dir, root}, Fetch::Get, board, p, net.downloader());
    CHECK(net.got.empty() && r[0].why.empty() && r[0].files.size() == 2 && r[0].files.back() == root + L"\\kb3-x64.msu");
}
TEST(tasks_no_duplicates_through_a_link) {
    auto root = freshDir(L"tasks_twins"); const auto dir = root + L"\\11.26100.x64";
    Progress p;
    putFile(root + L"\\kb1-x64.msu", "same");
    CHECK(_wsystem((L"mklink /J \"" + dir + L"\" \"" + root + L"\" >nul").c_str()) == 0);
    CHECK(duplicatesIn({dir, root}, {}, p).empty());
    RemoveDirectoryW(dir.c_str());
}
TEST(tasks_fetch_one_fails) {
    auto dir = freshDir(L"tasks_fetch_fails");
    Settings settings(L"tasks_fetch_fails");
    Progress p; Board board; Net net;
    net.during = [](const CatalogFile& f, Progress&) { if (f.name == L"kb2-x64.msu") throw Error("no\r\nway"); };
    auto r = fetchRows({wanted(L"KB1"), wanted(L"KB2"), wanted(L"KB3")}, dir, Fetch::Get, board, p, net.downloader());
    CHECK(r[0].why.empty() && r[2].why.empty() && !r[1].why.empty() && r[1].why.find(L'\n') == std::wstring::npos);
    CHECK(board.all().at(L"KB2").stage == Stage::Failed && board.all().at(L"KB2").why == r[1].why && board.all().at(L"KB3").stage == Stage::Done);
    Wanted huge = wanted(L"KB7"); huge.entry.size = 1ull << 60;
    CHECK_THROWS(fetchRows({huge}, dir, Fetch::Get, board, p, net.downloader()));
    CHECK(!net.got.contains(L"kb7-x64.msu"));             // not enough space: nothing begins
}
TEST(tasks_fetch_another_kind_of_file) {
    auto dir = freshDir(L"tasks_fetch_kind");
    Settings settings(L"tasks_fetch_kind");
    Progress p; Board board; Net net;
    putFile(dir + L"\\kb1-x64.cab", "of the user");
    auto r = fetchRows({wanted(L"KB1", dir + L"\\kb1-x64.cab")}, dir, Fetch::Check, board, p, net.downloader());
    CHECK(!r[0].damaged && !r[0].why.empty());            // the checksum of the .msu says nothing about it
}
// KB5139773 for Windows 10 is made of two files, and both have the numbers of other updates
Downloader twoOthers(Net& net) {
    auto d = net.downloader();
    d.files = [](const CatalogEntry&, Progress&) { std::vector<CatalogFile> f; for (auto n : {L"windows10.0-kb11-x64-ndp481.msu", L"windows10.0-kb12-x64-ndp48.msu"}) f.push_back({L"u", n, Net::hashOf(n), ""}); return f; };
    return d;
}
TEST(tasks_fetch_files_with_other_numbers) {
    auto dir = freshDir(L"tasks_fetch_others");
    Settings settings(L"tasks_fetch_others");
    Progress p; Board board; Net net;
    const auto one = dir + L"\\windows10.0-kb11-x64-ndp481.msu", two = dir + L"\\windows10.0-kb12-x64-ndp48.msu";
    auto r = fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, twoOthers(net));
    CHECK(r[0].files == (std::vector<std::wstring>{one, two}) && net.got.size() == 2);
    CatalogEntry ten{};
    ten.kb = L"KB10", ten.dotnet = true;
    Edition edition;
    edition.build = 26100;
    auto state = [&] { return foundRows({ten}, edition, nullptr, {}, downloadsIn(dir)).at(0); };
    CHECK(state().file == FileState::Verified && state().path == one && state().more == std::vector<std::wstring>{two});
    CHECK(loadList(L"verified.txt").find("\tKB10/2\t" + Net::hashOf(L"windows10.0-kb12-x64-ndp48.msu")) != std::string::npos);
    CHECK(fetchRows({wanted(L"KB10", one)}, dir, Fetch::Get, board, p, twoOthers(net))[0].files.size() == 2 && net.got.size() == 2);       // nothing again
    putFile(two, "damaged");
    CHECK(state().file == FileState::Unverified);
    auto both = wanted(L"KB10", one);
    both.more = {two};
    r = fetchRows({both}, dir, Fetch::Check, board, p, twoOthers(net));
    CHECK(r[0].damaged && r[0].files == std::vector<std::wstring>{one} && state().file == FileState::Unverified);      // it is still known what it is
    both.damaged = true;
    CHECK(fetchRows({both}, dir, Fetch::Get, board, p, twoOthers(net))[0].files == (std::vector<std::wstring>{one, two}) && net.got.size() == 3 && state().file == FileState::Verified);
    fs::remove(two);
    CHECK(state().file == FileState::None);
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, twoOthers(net));
    r = fetchRows({wanted(L"KB10", one)}, dir, Fetch::Check, board, p, twoOthers(net));      // compared with the file of its name, not with the last one
    CHECK(r[0].why.empty() && !r[0].damaged);
    putFile(dir + L"\\mine.msu", utf8(L"windows10.0-kb11-x64-ndp481.msu"));                 // or with the one that has its content
    r = fetchRows({wanted(L"KB10", dir + L"\\mine.msu")}, dir, Fetch::Check, board, p, twoOthers(net));
    CHECK(r[0].why.empty() && !r[0].damaged);
}
// KB10 is made of these now
Downloader madeOf(Net& net, std::vector<std::wstring> names) {
    auto d = net.downloader();
    d.files = [names](const CatalogEntry&, Progress&) { std::vector<CatalogFile> f; for (auto& n : names) f.push_back({L"u", n, Net::hashOf(n), ""}); return f; };
    return d;
}
TEST(tasks_fetch_update_that_was_changed) {
    auto dir = freshDir(L"tasks_fetch_changed");
    Settings settings(L"tasks_fetch_changed");
    Progress p; Board board; Net net;
    const std::wstring a = L"kb11-x64.msu", b = L"kb12-x64.msu", c = L"kb13-x64.msu", d = L"kb14-x64.msu";
    auto at = [&](const std::wstring& n) { return dir + L"\\" + n; };
    CatalogEntry ten{}; ten.kb = L"KB10", ten.dotnet = true;
    Edition edition; edition.build = 26100;
    auto state = [&] { return foundRows({ten}, edition, nullptr, {}, downloadsIn(dir)).at(0); };
    auto all = wanted(L"KB10", at(a));
    all.more = {at(b), at(c)};
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, madeOf(net, {a, b, c}));
    CHECK(state().file == FileState::Verified && state().more.size() == 2);
    // One less
    auto r = fetchRows({all}, dir, Fetch::Check, board, p, madeOf(net, {a, b}))[0];
    CHECK(!r.damaged && r.why.empty() && r.files.size() == 3 && state().file == FileState::Verified && state().more == std::vector<std::wstring>{at(b)});
    CHECK(std::ranges::all_of(downloadsIn(dir), &OnDisk::verified));           // the third one is still a good file
    // Another one
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, madeOf(net, {a, b, c}));
    r = fetchRows({all}, dir, Fetch::Check, board, p, madeOf(net, {a, d}))[0];
    CHECK(!r.damaged && r.why.find(c) != std::wstring::npos && r.why.find(L"no longer") != std::wstring::npos && state().file == FileState::None);
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, madeOf(net, {a, d}));
    CHECK(state().file == FileState::Verified && state().path == at(a) && state().more == std::vector<std::wstring>{at(d)});
    // A single one with its own number
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, madeOf(net, {L"kb10-x64.msu"}));
    CHECK(state().file == FileState::Verified && state().path == at(L"kb10-x64.msu") && state().more.empty());
    // What is really damaged is still said to be, and only that
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, madeOf(net, {a, b, c}));
    putFile(at(a), "damaged");
    r = fetchRows({all}, dir, Fetch::Check, board, p, madeOf(net, {a, b}))[0];
    CHECK(r.damaged && (r.files == std::vector<std::wstring>{at(b), at(c)}));
}
TEST(tasks_duplicate_takes_over_what_is_known) {
    auto dir = freshDir(L"tasks_twin_knows");
    Settings settings(L"tasks_twin_knows");
    Progress p; Board board; Net net;
    const auto two = dir + L"\\windows10.0-kb12-x64-ndp48.msu", mine = dir + L"\\mine.msu";
    fetchRows({wanted(L"KB10")}, dir, Fetch::Get, board, p, twoOthers(net));
    fs::copy_file(two, mine);
    CHECK(duplicatesIn(dir, {mine}, p) == std::vector<std::wstring>{two});     // the user's is on the list
    fs::remove(two);
    for (auto& f : downloadsIn(dir)) CHECK(f.verified && f.of.size() == 1 && f.of[0].kb == L"KB10" && f.of[0].files == 2);
    net.got.clear();
    CHECK(fetchRows({wanted(L"KB10", mine)}, dir, Fetch::Get, board, p, twoOthers(net))[0].files.back() == mine && net.got.empty());
}
TEST(tasks_files_that_folders_were_made_of) {             // also in an earlier run
    Bench w(L"tasks_made_from");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made);
    const auto file = w.o.updates[0].file;
    CHECK(std::ranges::count(filesInFolders(w.o.work, w.p), file) == 1);
    { Held open(w.o.temp + L"\\builds.csv", 0); CHECK(std::ranges::count(filesInFolders(w.o.work, w.p), file) == 0); }
    putFile(w.o.temp + L"\\builds.csv", "rubbish");
    CHECK(std::ranges::count(filesInFolders(w.o.work, w.p), file) == 0 && filesInFolders(w.dir + L"\\none", w.p).empty() && filesInFolders(L"", w.p).empty());
}
TEST(tasks_fetch_good_file_of_another_update) {           // the good copy of one file is not taken for the other
    auto dir = freshDir(L"tasks_fetch_other_good");
    Settings settings(L"tasks_fetch_other_good");
    Progress p; Board board; Net net;
    const auto one = dir + L"\\windows10.0-kb11-x64-ndp481.msu";
    putFile(one, utf8(fileOf(one)));
    noteVerified(one, true, p);                           // as 0.05 did: without what it is
    CHECK(downloadsIn(dir)[0].verified && loadList(L"verified.txt").find(".msu\n") != std::string::npos);
    const auto r = fetchRows({wanted(L"KB10", one)}, dir, Fetch::Get, board, p, twoOthers(net));
    CHECK(net.got == std::multiset<std::wstring>{L"windows10.0-kb12-x64-ndp48.msu"} && r[0].files.size() == 2 && r[0].files[0] == one);
}
TEST(tasks_fetch_when_the_catalog_asks_to_wait) {
    auto dir = freshDir(L"tasks_fetch_busy");
    Settings settings(L"tasks_fetch_busy");
    Progress p; Board board; Net net;
    auto d = net.downloader();
    std::atomic<int> asked = 0;
    d.files = [&](const CatalogEntry&, Progress&) -> std::vector<CatalogFile> { asked++; Sleep(50); throw CatalogBusy("wait"); };
    std::vector<Wanted> all;
    for (auto kb : {L"KB1", L"KB2", L"KB3", L"KB4", L"KB5", L"KB6", L"KB7"}) all.push_back(wanted(kb));
    const auto r = fetchRows(all, dir, Fetch::Get, board, p, d);
    CHECK(asked <= 3 && std::ranges::all_of(r, [](auto& x) { return x.why == L"wait"; }));
}
TEST(tasks_what_a_wim_is_made_of) {
    Bench w(L"tasks_made_of");
    w.stage();
    w.add(patch());
    CHECK(::has(whatIsIn(w.build().wim, w.p), "KB300") && whatIsIn(image4000(), w.p).empty());
    putFile(w.dir + L"\\x.wim", "no WIM");
    CHECK(whatIsIn(w.dir + L"\\x.wim", w.p).empty() && whatIsIn(w.dir + L"\\none.wim", w.p).empty());
}
TEST(tasks_copy_only_to_the_drive_that_was_chosen) {
    wchar_t root[MAX_PATH]{};
    DWORD serial = 0;
    CHECK(GetVolumePathNameW(freshDir(L"tasks_drive").c_str(), root, MAX_PATH) && GetVolumeInformationW(root, nullptr, 0, &serial, nullptr, nullptr, nullptr, 0) && serial);
    requireDrive(root, serial);
    CHECK(::has(message([&] { requireDrive(root, serial + 1); }), "another drive") && ::has(message([&] { requireDrive(L"?:\\", serial); }), "another drive"));
}
TEST(tasks_copy_after_the_drive_was_exchanged) {          // while a question is open: the stick that is there now keeps what it has
    const auto dir = freshDir(L"tasks_exchanged"), to = dir + L"\\to", chosen = dir + L"\\chosen", other = dir + L"\\other";
    Progress p;
    putFile(dir + L"\\a.wim", "new");
    auto exchange = [&] { fs::rename(to, chosen), fs::rename(other, to); };
    auto still = [&] { if (!there(to + L"\\chosen.txt")) throw Error("There is another drive."); };
    for (auto when : {"question", "copied"}) {
        for (auto& d : {to, chosen, other}) fs::remove_all(d);
        for (auto& d : {to, other}) putFile(d + L"\\a.wim", "old");
        putFile(to + L"\\chosen.txt", "x");
        putFile(other + L"\\a.wim" + kPart, "new");             // the same as ours, so that comparing does not help
        const bool asks = *when == 'q';
        Fault f([&](const std::wstring& at) { if (!asks && at == L"copied") exchange(); });
        CHECK(::has(message([&] { runCopy(dir + L"\\a.wim", to, p, [&](auto&) { if (asks) exchange(); return true; }, false, still); }), "another drive"));
        CHECK(readFile(to + L"\\a.wim") == bytes("old") && readFile(chosen + L"\\a.wim") == bytes("old") && there(to + L"\\a.wim" + kPart));
    }
}
TEST(tasks_copy_onto_a_list_that_cannot_be_read) {        // is not one of somebody else
    Bench w(L"tasks_copy_unread");
    w.stage();
    CHECK(w.build().end == BuildResult::End::Made);
    const auto to = w.dir + L"\\to", file = to + L"\\a.txt";
    putFile(file, "x");
    std::unique_ptr<void, decltype(&CloseHandle)> held(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr), CloseHandle);
    CHECK(runCopy(w.o.wim, to, w.p, w.ask(), true).refused && w.asked.size() == 1 && ::has(w.asked[0].more, "a.txt cannot be read") && !::has(w.asked[0].more, "not written by this program"));
    const auto c = runCopy(w.o.wim, to, w.p, w.ask());
    CHECK(there(to + L"\\a.wim") && !c.refused && ::has(c.remark, "a.txt") && ::has(c.remark, "cannot be read"));
}
TEST(tasks_list_of_patches) {
    Bench w(L"tasks_list");
    w.stage();
    w.add(patch());
    UpdateInfo bad; bad.file = w.dir + L"\\bad.cab"; bad.kb = L"KB9";
    putFile(bad.file, "rubbish");
    w.o.updates.push_back(bad);
    w.answer = true;                                      // without the bad one
    const auto file = w.dir + L"\\WIM\\a.txt";
    auto r = w.build();
    CHECK(r.end == BuildResult::End::Made && there(file) && listedWim(file) == Wim(w.o.wim, w.p).guid());
    const auto text = there(file) ? readFile(file) : Bytes();
    const std::string all(text.begin(), text.end());
    for (auto part : {"KB300", "10.0.9999.1", ".NET", "KB9 was not added", "26200.2000", "Pro", "install.wim", "WinSxSForge"}) CHECK(::has(all, part));
    CHECK(all.find("tasks_list") == all.npos);            // no folders: others read it
    putFile(file, "my notes");
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && readFile(file) == bytes("my notes") && std::ranges::count_if(r.remarks, [](auto& x) { return x.find(L"list of patches") != x.npos; }) == 1);
    fs::remove(file);
    fs::create_directories(file);                         // it cannot be written: the WIM is there all the same
    r = w.build();
    CHECK(r.end == BuildResult::End::Made && there(w.o.wim) && std::ranges::count_if(r.remarks, [](auto& x) { return x.find(L"list of patches") != x.npos; }) == 1);
}
TEST(tasks_list_of_the_wim_that_got_another_name) {
    Bench w(L"tasks_list_late");
    w.stage();
    CHECK(w.build().end == BuildResult::End::Made);
    const auto first = listedWim(w.dir + L"\\WIM\\a.txt");
    std::unique_ptr<Held> reader;
    Fault f([&](const std::wstring& at) { if (at == L"wim-verified") reader = std::make_unique<Held>(w.o.wim); });
    const auto r = w.build();
    CHECK(first && r.wim.ends_with(L"a (2).wim") && listedWim(w.dir + L"\\WIM\\a.txt") == first && listedWim(w.dir + L"\\WIM\\a (2).txt") == Wim(r.wim, w.p).guid());
}
TEST(tasks_copy_with_the_list) {
    Bench w(L"tasks_copy_list");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made);
    const auto from = w.dir + L"\\WIM\\a.txt", to = w.dir + L"\\to", file = to + L"\\a.txt";
    auto copy = [&](bool list) { return runCopy(w.o.wim, to, w.p, w.ask(), list); };
    auto c = copy(false);
    CHECK(there(to + L"\\a.wim") && !there(file) && c.list.empty() && c.remark.empty());
    CHECK(copy(true).refused && w.asked.size() == 1 && !there(file));
    w.answer = true;
    c = copy(true);
    CHECK(c.list == file && c.remark.empty() && there(file) && readFile(file) == readFile(from));
    w.asked.clear();
    c = copy(false);                                      // it is the one of this WIM: it stays, and nobody is asked about it
    CHECK(there(file) && w.asked.size() == 1 && w.asked[0].more.find(L"a.txt") == std::wstring::npos);
    putFile(file, "my notes");
    w.asked.clear(), w.answer = false;
    CHECK(copy(true).refused && w.asked.size() == 1 && ::has(w.asked[0].more, "a.txt") && ::has(w.asked[0].more, "not written by this program") && readFile(file) == bytes("my notes"));
    w.answer = true;
    CHECK(!copy(false).refused && readFile(file) == bytes("my notes"));                      // and it is no business of a copy without the list
    c = copy(true);
    CHECK(c.list == file && readFile(file) == readFile(from));
    fs::remove(to + L"\\a.wim"), putFile(file, "my notes"), w.asked.clear(), w.answer = false;                  // only the text file is there: asks too
    CHECK(copy(true).refused && w.asked.size() == 1 && !there(to + L"\\a.wim"));
}
TEST(tasks_copy_of_an_older_wim_with_a_list) {
    Bench w(L"tasks_copy_older");
    w.stage();
    w.add(patch());
    CHECK(w.build().end == BuildResult::End::Made);
    const auto from = w.dir + L"\\WIM\\a.txt", to = w.dir + L"\\to", file = to + L"\\a.txt";
    const auto id = Wim(w.o.wim, w.p).guid();
    w.answer = true;
    for (auto now : {"", "my notes", "other"}) {          // none, that of somebody else, and that of another WIM
        fs::remove(from);
        if (*now == 'o') writeList(from, listText(WimList{L"0x1"}, L"a.wim"));
        else if (*now) putFile(from, now);
        const auto before = there(from) ? readFile(from) : Bytes();
        auto c = runCopy(w.o.wim, to, w.p, w.ask(), true);
        CHECK(c.list == file && c.remark.empty() && listedWim(file) == id);
        const auto text = there(file) ? readFile(file) : Bytes();
        CHECK(::has(std::string(text.begin(), text.end()), "KB300") && (there(from) ? readFile(from) : Bytes()) == before);
    }
    putFile(w.dir + L"\\x.wim", "no WIM");
    auto c = runCopy(w.dir + L"\\x.wim", to, w.p, w.ask(), true);
    CHECK(there(c.file) && c.list.empty() && !c.remark.empty() && !there(to + L"\\x.txt"));
}
TEST(tasks_list_never_stays_beside_another_wim) {
    Bench w(L"tasks_list_stale");
    w.stage();
    CHECK(w.build().end == BuildResult::End::Made);
    const auto to = w.dir + L"\\to", file = to + L"\\a.txt";
    fs::create_directories(to);
    w.answer = true;
    putFile(to + L"\\a.wim", "older"), writeList(file, listText(WimList{L"0x1"}, L"a.wim"));
    auto c = runCopy(w.o.wim, to, w.p, w.ask());
    CHECK(w.asked.size() == 1 && ::has(w.asked[0].more, "a.txt") && !there(file) && there(c.file) && c.remark.empty());
    for (bool stop : {false, true}) {                     // the WIM is copied, whatever becomes of the list
        writeList(file, listText(WimList{L"0x1"}, L"a.wim"));
        int n = 0;
        Fault f([&](const std::wstring& at) { if (at != L"copied" || ++n < 2) return; if (stop) w.p.cancel = true; else throw Error("disk trouble"); });
        c = runCopy(w.o.wim, to, w.p, w.ask(), true);
        w.p.cancel = false;
        CHECK(n == 2 && there(c.file) && c.list.empty() && !c.remark.empty() && !there(file) && !there(file + kPart));
    }
    putFile(to + L"\\last month.txt.forge-tmp", "x");     // of a copy that was cut off
    runCopy(w.o.wim, to, w.p, w.ask(), true);
    CHECK(!there(to + L"\\last month.txt.forge-tmp"));
}
TEST(tasks_fetch_space_for_a_damaged_file) {
    auto dir = freshDir(L"tasks_fetch_space");
    Settings settings(L"tasks_fetch_space");
    Progress p; Board board; Net net;
    putFile(dir + L"\\kb1-x64 (1).msu", "damaged");
    auto w = wanted(L"KB1", dir + L"\\kb1-x64 (1).msu");
    w.entry.size = 1ull << 60;
    w.damaged = true;
    CHECK_THROWS(fetchRows({w}, dir, Fetch::Get, board, p, net.downloader()));
    CHECK(net.got.empty());
}
TEST(tasks_fetch_that_tries_again) {
    auto dir = freshDir(L"tasks_fetch_connection");
    Settings settings(L"tasks_fetch_connection");
    Progress p; Board board; Net net;
    std::wstring seen;
    net.during = [&](const CatalogFile&, Progress& mine) { mine.step(kTryingAgain, 5, 10); seen += barText(board.all().at(L"KB1")).first + L"|"; };
    CHECK(fetchRows({wanted(L"KB1")}, dir, Fetch::Get, board, p, net.downloader())[0].why.empty());
    CHECK(seen == L"Waiting to try again|Waiting to try again|");
}
TEST(tasks_fetch_stopped) {
    auto dir = freshDir(L"tasks_fetch_stop");
    Settings settings(L"tasks_fetch_stop");
    Progress p; Board board; Net net;
    net.during = [&](const CatalogFile& f, Progress& mine) { if (f.name == L"shared.msu") return; p.cancel = true; while (!mine.cancel) Sleep(1); throw Cancelled{}; };
    std::vector<Wanted> all;
    for (auto kb : {L"KB1", L"KB2", L"KB3", L"KB4", L"KB5"}) all.push_back(wanted(kb));
    CHECK_THROWS_AS(fetchRows(all, dir, Fetch::Get, board, p, net.downloader()), Cancelled);
    CHECK(board.all().size() == 5 && std::ranges::all_of(board.all(), [](auto& b) { return b.second.stage == Stage::Stopped; }));
}
