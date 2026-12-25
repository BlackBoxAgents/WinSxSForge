#include "fakes.h"
#include "cleanup.h"
#include "loader.h"
#include "startover.h"
#include <algorithm>
#include <memory>
#include <regex>
using namespace forge;
namespace fs = std::filesystem;

static std::wstring comp(const std::wstring& name, uint32_t n) { return L"amd64_" + name + L"_31bf3856ad364e35_10.0.26100." + std::to_wstring(n) + L"_none_0123456789abcdef"; }
static Files imageFiles(uint32_t n) {
    Files f{{L"Catalogs\\" + std::to_wstring(n) + L".cat", "catalog"}};
    for (auto name : {L"microsoft-windows-ntdll", L"a"}) {
        f[comp(name, n) + L"\\sub\\" + name + L".dll"] = std::to_string(n);
        f[L"Manifests\\" + comp(name, n) + L".manifest"] = "<assembly />";
    }
    return f;
}
static const std::wstring& image100() { static auto f = makeWim(freshDir(L"startover_100"), L"26200", L"100", imageFiles(100)); return f; }
static const std::wstring& image200() { static auto f = makeWim(freshDir(L"startover_200"), L"26200", L"200", imageFiles(200)); return f; }
static const std::wstring& patch300() {
    static auto f = [] {
        auto net = utf8(comp(L"net", 300));
        return makeCab(freshDir(L"startover_300"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_DotNetRollup\" version=\"10.0.9999.1\" processorArchitecture=\"amd64\" language=\"neutral\" />"
            "<package identifier=\"KB300\" releaseType=\"Update\"></package></assembly>"}, {net + ".manifest", "<assembly><file name=\"net.dll\" /></assembly>"}, {net + "\\net.dll", "net"}});
    }();
    return f;
}

static const wchar_t* const kNames[][2] = {{L"WinSxS", L"WinSxS_old"}, {L"builds.csv", L"builds_old.csv"}, {L"builds", L"builds_old"}};
static bool there(const std::wstring& path) { return GetFileAttributesW(longPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::string textOf(const std::wstring& file) { auto b = readFile(file); return {b.begin(), b.end()}; }
// A whole source, under its normal names or its old ones: path -> content
static Files state(const std::wstring& root, bool old = false) {
    Files files;
    for (auto& n : kNames) {
        auto path = root + L"\\" + n[old];
        if (!there(path)) continue;
        if (!fs::is_directory(path)) files[n[0]] = textOf(path);
        else for (auto& [rel, size] : filesUnder(path)) files[std::wstring(n[0]) + L"\\" + rel] = textOf(path + L"\\" + rel);
    }
    return files;
}
static bool noneOf(const std::wstring& root, std::initializer_list<const wchar_t*> names) {
    for (auto n : names) if (there(root + L"\\" + n)) { printf("  still there: %s\n", utf8(n).c_str()); return false; }
    return true;
}
static void copyTree(const std::wstring& from, const std::wstring& to) {               // what a killed program leaves: its locks hold nothing any more
    for (auto& e : fs::recursive_directory_iterator(from)) {
        auto at = to + e.path().wstring().substr(from.size());
        if (e.is_directory()) fs::create_directories(at);
        else if (e.path().filename() == L"_running.lock") putFile(at, "");
        else fs::copy_file(e.path(), at);
    }
}
struct Held {                                             // a file that a PC reads
    HANDLE h;
    explicit Held(const std::wstring& file) : h(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)) { if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open"); }
    void release() { if (h) CloseHandle(h); h = nullptr; }
    ~Held() { release(); }
};
struct Stopped {};
static const std::wstring kOldFile = L"\\WinSxS\\" + comp(L"a", 100) + L"\\sub\\a.dll", kNewFile = L"\\WinSxS\\" + comp(L"a", 200) + L"\\sub\\a.dll";

// A source with build 100
struct Over {
    std::wstring root;
    Progress p;
    std::wstring log, warned;
    Files before;
    explicit Over(const wchar_t* name) : root(freshDir(name)) {
        p.log = [this](const std::wstring& m) { log += m + L"\n"; };
        p.warn = [this](const std::wstring& m) { warned += m + L"\n"; };
        {
            RepairSource s(root, p);
            loadFiles({image100()}, s, p);
        }
        before = state(root);
    }
    Over(const wchar_t* name, const std::wstring& copyOf) : root(freshDir(name)) {
        p.warn = [this](const std::wstring& m) { warned += m + L"\n"; };
        copyTree(copyOf, root);
        before = state(root);
    }
    bool untouched() { return state(root) == before && noneOf(root, {L"_new", L"WinSxS_old", L"builds_old.csv", L"builds_old", L"_staging"}); }
    bool unfinished(const Files& fresh) {                 // the old one in place, the new one ready
        return state(root) == before && state(root + L"\\_new") == fresh && there(root + L"\\_new\\complete") && noneOf(root, {L"WinSxS_old", L"builds_old.csv", L"builds_old", L"_new\\swapping"});
    }
    bool finished(const Files& fresh) { return state(root) == fresh && state(root, true) == before && noneOf(root, {L"_new", L"_staging"}); }
    std::string open() {                                  // what opening the folder says
        RepairSource s(root, p);
        return s.problem;
    }
};
// One with a finished new source that is not in place yet; built once, copied for every use
static const std::wstring& ready() {
    static auto root = [] {
        Over o(L"startover_ready");
        RepairSource s(o.root, o.p);
        CHECK(buildFresh(s, {image200(), {}}, o.p).empty());
        return o.root;
    }();
    return root;
}
static Files fresh() { return state(ready() + L"\\_new"); }

TEST(startover_ok) {
    Over o(L"startover_ok");
    RepairSource s(o.root, o.p);
    CHECK(buildFresh(s, {image200(), {}}, o.p).empty());
    CHECK(o.unfinished(state(o.root + L"\\_new")));       // PCs can go on using the old one
    auto names = namesIn(o.root + L"\\_new");
    std::ranges::sort(names);
    CHECK((names == std::vector<std::wstring>{L"WinSxS", L"builds", L"builds.csv", L"complete"}));
    CHECK(swapIn(s, o.p) == SwapResult::Done);
    auto now = state(o.root);
    for (auto& [path, content] : imageFiles(200)) CHECK(now[L"WinSxS\\" + path] == content);
    CHECK(s.inventory().size() == imageFiles(200).size());
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].build == L"26200.200" && s.history().componentsOf(rows[0]).exact && s.history().componentsOf(rows[0]).names.size() == 2);
    CHECK(state(o.root, true) == o.before && noneOf(o.root, {L"_new"}));
    CHECK(message([&] { loadFiles({image100()}, s, o.p); }) == "(no Error)" && s.history().rows().size() == 2);
}

TEST(startover_patches) {                                 // the same result as loading the same files into an empty folder
    Over o(L"startover_patches"), plain(L"startover_plain", freshDir(L"startover_nothing"));
    {
        RepairSource s(plain.root, plain.p);
        loadFiles({image200(), patch300()}, s, plain.p);
    }
    RepairSource s(o.root, o.p);
    CHECK(buildFresh(s, {image200(), {patch300()}}, o.p).empty() && swapIn(s, o.p) == SwapResult::Done);
    auto rowTexts = [](const std::wstring& root) {
        std::wstring t;
        for (auto& r : History(root).rows()) t += r.build + L"|" + r.edition + L"|" + std::to_wstring(r.added) + L"|" + r.gb + L"|" + r.source + L"|" + r.id + L"\n";
        return t;
    };
    auto got = state(o.root), expected = state(plain.root);
    got.erase(L"builds.csv"); expected.erase(L"builds.csv");                // the times may differ
    CHECK(got == expected && got.contains(L"WinSxS\\" + comp(L"net", 300) + L"\\net.dll") && rowTexts(o.root) == rowTexts(plain.root));
}

TEST(startover_bad_image) {
    Over o(L"startover_bad_image");
    putFile(o.root + L"\\bad.wim", "not an image");
    {
        RepairSource s(o.root, o.p);
        CHECK(has(message([&] { buildFresh(s, {o.root + L"\\bad.wim", {patch300()}}, o.p); }), "bad.wim"));
        CHECK(has(message([&] { swapIn(s, o.p); }), "no finished new source"));
        CHECK(o.untouched() && message([&] { s.requireReady(); }) == "(no Error)");
    }
    CHECK(o.open().empty() && o.untouched());
}

TEST(startover_bad_patch) {
    Over o(L"startover_bad_patch");
    putFile(o.root + L"\\bad.cab", "not a cab");
    RepairSource s(o.root, o.p);
    auto failed = utf8(buildFresh(s, {image200(), {o.root + L"\\bad.cab", patch300()}}, o.p));
    CHECK(has(failed, "bad.cab: ") && failed.find("300") == failed.npos);
    CHECK(swapIn(s, o.p) == SwapResult::Done && s.history().rows().size() == 2);            // the good one went in
    CHECK(there(o.root + L"\\WinSxS\\" + comp(L"net", 300) + L"\\net.dll"));
}

TEST(startover_cancel) {
    for (auto [point, count] : {std::pair{L"extracted", 1}, {L"extracted", 2}, {L"moved", 2}, {L"fresh-loaded", 1}}) {
        Over o(L"startover_cancel");
        {
            RepairSource s(o.root, o.p);
            int left = count;
            Fault f([&](const std::wstring& n) { if (n == point && !--left) o.p.cancel = true; });
            CHECK_THROWS_AS(buildFresh(s, {image200(), {patch300()}}, o.p), Cancelled);
            CHECK(left == 0 && o.untouched());
        }
        o.p.cancel = false;
        CHECK(o.open().empty() && o.untouched());
    }
}

TEST(startover_old_left) {
    for (auto& n : kNames) {
        Over o(L"startover_old_left");
        auto old = o.root + L"\\" + n[1];
        putFile(wcschr(n[1], L'.') ? old : old + L"\\x.dll", "from last time");
        RepairSource s(o.root, o.p);
        // Lists without a WinSxS_old may be the right ones of this source: never say "delete"
        std::string advice = n[0] == std::wstring(L"WinSxS") ? "Delete it first." : "Move it somewhere else first.";
        CHECK(has(message([&] { buildFresh(s, {image200(), {}}, o.p); }), (utf8(n[1]) + " is left from an earlier start over. " + advice).c_str()));
        CHECK(state(o.root) == o.before && noneOf(o.root, {L"_new"}));
        deleteOld(s, o.p);
        CHECK(o.untouched());
        CHECK(buildFresh(s, {image200(), {}}, o.p).empty() && swapIn(s, o.p) == SwapResult::Done);
        // It can also turn up while the new source waits
        Over later(L"startover_old_left_later", ready());
        Held reads(later.root + kOldFile);
        old = later.root + L"\\" + n[1];
        RepairSource waiting(later.root, later.p);
        reads.release();
        putFile(wcschr(n[1], L'.') ? old : old + L"\\x.dll", "from last time");
        CHECK(has(message([&] { swapIn(waiting, later.p); }), advice.c_str()));
        CHECK(state(later.root) == later.before && state(later.root + L"\\_new") == fresh());
        deleteOld(waiting, later.p);
        CHECK(swapIn(waiting, later.p) == SwapResult::Done && later.finished(fresh()));
    }
}

// ---- In use ----

TEST(startover_in_use) {
    Over o(L"startover_in_use");
    RepairSource s(o.root, o.p);
    CHECK(buildFresh(s, {image200(), {}}, o.p).empty());
    auto built = state(o.root + L"\\_new");
    Held reads(o.root + kOldFile);
    CHECK(swapIn(s, o.p) == SwapResult::InUse && o.unfinished(built));
    CHECK(has(utf8(o.warned), "WinSxS (Windows error 5)") && has(utf8(o.warned), "still in place"));
    CHECK(has(message([&] { loadFiles({image200()}, s, o.p); }), "_new"));                  // it would be lost at the swap
    CHECK(has(message([&] { buildFresh(s, {image200(), {}}, o.p); }), "_new") && o.unfinished(built));
    reads.release();
    CHECK(swapIn(s, o.p) == SwapResult::Done && o.finished(built));
}

TEST(startover_in_use_at_opening) {
    Over o(L"startover_in_use_opening", ready());
    Held reads(o.root + kOldFile);
    RepairSource s(o.root, o.p);
    CHECK(has(s.problem, "still in place") && wide(s.problem) + L"\n" == o.warned && !s.undone && o.unfinished(fresh()));
    CHECK(s.history().rows().size() == 1 && s.family() == 26100 && s.inventory().size() == imageFiles(100).size());        // the window can show it
    CleanPlan plan;
    for (auto& change : std::vector<std::function<void()>>{[&] { loadFiles({image200()}, s, o.p); }, [&] { addImage(image200(), L"x", s, o.p); }, [&] { addPackage(patch300(), s, o.p); },
             [&] { indexSource(s, o.p); }, [&] { applyKeep(s, plan, {100}, o.p); }, [&] { buildFresh(s, {image200(), {}}, o.p); }})
        CHECK(message(change) == s.problem);
    CHECK(o.unfinished(fresh()));
    reads.release();
    CHECK(swapIn(s, o.p) == SwapResult::Done && o.finished(fresh()));                       // tried again by the user
    CHECK(s.problem.empty() && message([&] { loadFiles({image100()}, s, o.p); }) == "(no Error)");
    Over later(L"startover_in_use_opening_2", ready());                                       // or by the next opening
    CHECK(later.open().empty() && later.finished(fresh()) && later.warned.empty());
}

TEST(startover_part_in_use) {                             // whichever rename fails: all of the old source is back
    for (auto file : {std::wstring(L"\\builds.csv"), L"\\builds\\" + namesIn(ready() + L"\\builds").at(0), L"\\_new" + kNewFile, std::wstring(L"\\_new\\builds.csv"), L"\\_new\\builds\\" + namesIn(ready() + L"\\_new\\builds").at(0)}) {
        Over o(L"startover_part_in_use", ready());
        Held reads(o.root + file);
        {
            RepairSource s(o.root, o.p);
            CHECK(has(s.problem, "still in place") && o.unfinished(fresh()));
            CHECK(swapIn(s, o.p) == SwapResult::InUse && o.unfinished(fresh()));
        }
        reads.release();
        CHECK(o.open().empty() && o.finished(fresh()));
    }
}

TEST(startover_back_interrupted) {                        // a stop while the old one is put back
    for (int stop = 1; stop <= 4; stop++) {
        Over o(L"startover_back_interrupted", ready());
        Held reads(o.root + L"\\builds\\" + namesIn(o.root + L"\\builds").at(0));
        {
            int at = 0;
            Fault f([&](const std::wstring& n) { if (n == L"swap-back" && ++at == stop) throw Stopped(); });
            CHECK_THROWS_AS(o.open(), Stopped);
        }
        reads.release();
        CHECK(o.open().empty() && o.finished(fresh()));
    }
}

TEST(startover_stuck_halfway) {                           // a PC reads the new one already, and the list is open in another program
    Over o(L"startover_stuck", ready());
    Held list(o.root + L"\\builds.csv");
    std::unique_ptr<Held> reads;
    {
        Fault f([&](const std::wstring& n) { if (n == L"swap-new-1") reads = std::make_unique<Held>(o.root + kNewFile); });
        RepairSource s(o.root, o.p);
        CHECK(has(s.problem, "not finished") && s.problem.find("still in place") == s.problem.npos);
        CHECK(message([&] { loadFiles({image100()}, s, o.p); }) == s.problem);
    }
    CHECK(there(o.root + kNewFile) && there(o.root + L"\\WinSxS_old"));
    reads.reset();
    list.release();
    CHECK(o.open().empty() && o.finished(fresh()));
}

TEST(startover_halfway_result) {                          // the caller must not say that the old source is in place
    Over o(L"startover_halfway", ready());
    Held list(o.root + L"\\builds.csv");
    std::unique_ptr<Held> reads;
    Fault f([&](const std::wstring& n) { if (n == L"swap-new-1" && !reads) reads = std::make_unique<Held>(o.root + kNewFile); });
    CHECK(swapOf(o.root) == Swap::Ready);
    RepairSource s(o.root, o.p);
    CHECK(swapIn(s, o.p) == SwapResult::Halfway && swapOf(o.root) == Swap::Halfway && there(o.root + L"\\WinSxS_old"));
    reads.reset();                                        // now it can go back, as long as the list is in use
    CHECK(swapIn(s, o.p) == SwapResult::InUse && swapOf(o.root) == Swap::Ready && o.unfinished(fresh()));
    list.release();
    CHECK(swapIn(s, o.p) == SwapResult::Done && swapOf(o.root) == Swap::None && o.finished(fresh()));
}

// ---- Interrupted ----

static void scriptWaits(const std::wstring& root) { fs::create_directories(root + L"\\WinSxS"); }         // Update-RepairSource.ps1 makes it before it waits for the lock

TEST(startover_build_interrupted) {                       // at every point: the old source until complete is there, the new one from then on
    Over o(L"startover_build_interrupted");
    std::vector<std::pair<std::wstring, std::wstring>> stops;
    {
        RepairSource s(o.root, o.p);
        Fault f([&](const std::wstring& n) {
            if (n == L"flushed") return;                  // that file is still open
            auto copy = freshDir((L"startover_killed_" + std::to_wstring(stops.size())).c_str());
            copyTree(o.root, copy);
            stops.emplace_back(n, copy);
        });
        CHECK(buildFresh(s, {image200(), {patch300()}}, o.p).empty());
    }
    auto built = state(o.root + L"\\_new");
    bool complete = false;
    for (auto& [name, root] : stops) {
        bool last = name == L"fresh-ready";
        Over killed(L"startover_killed", root);
        complete |= there(killed.root + L"\\_new\\complete");
        CHECK(complete == (last || there(killed.root + L"\\_new\\complete")));
        CHECK(killed.open().empty());
        CHECK(complete ? killed.finished(built) : killed.untouched());
        fs::remove_all(root);
    }
    for (auto name : {L"extracted", L"moving", L"moved", L"fresh-loaded", L"fresh-ready"}) CHECK(std::ranges::count(stops, name, &std::pair<std::wstring, std::wstring>::first) > 0);
    CHECK(complete && stops.back().first == L"fresh-ready");
}

// An old source that lacks something. 1: made by the script, so without builds; 2: without builds.csv as well; 3: nothing was ever loaded
static std::unique_ptr<Over> lacking(const wchar_t* name, int lacks) {
    auto o = std::make_unique<Over>(name, ready());
    if (lacks) fs::remove_all(o->root + L"\\builds");
    if (lacks > 1) fs::remove(o->root + L"\\builds.csv");
    if (lacks > 2) { fs::remove_all(o->root + L"\\WinSxS"); scriptWaits(o->root); }
    o->before = state(o->root);
    if (lacks > 1) o->before[L"builds.csv"] = "";         // the swap puts an empty one for it
    return o;
}

TEST(startover_swap_interrupted) {                        // a stop at every point, and a second one at every point of the recovery
    for (int lacks = 0; lacks < 4; lacks++) {
        auto prepare = [&] { return lacking(L"startover_swap_interrupted", lacks); };
        std::vector<std::wstring> points;
        {
            auto o = prepare();
            Fault f([&](const std::wstring& n) { points.push_back(n); });
            CHECK(o->open().empty() && o->finished(fresh()));
        }
        std::vector<std::wstring> expected{L"swap-started", L"swap-old-1", L"swap-new-1"};
        if (lacks < 2) expected.push_back(L"swap-old-2");
        expected.push_back(L"swap-new-2");
        if (lacks < 1) expected.push_back(L"swap-old-3");
        expected.push_back(L"swap-new-3");
        CHECK(points == expected);
        for (size_t stop = 0; stop < points.size(); stop++)
            for (size_t again = 0; again <= points.size() - stop; again++) {
                auto o = prepare();
                size_t at = 0;
                {
                    Fault f([&](const std::wstring&) { if (at++ == stop) throw Stopped(); });
                    CHECK_THROWS_AS(o->open(), Stopped);
                }
                {
                    at = 0;
                    Fault f([&](const std::wstring&) { if (at++ == again) throw Stopped(); });
                    try { o->open(); } catch (const Stopped&) {}
                }
                CHECK(o->open().empty() && o->finished(fresh()) && o->warned.empty());
            }
    }
}

static std::unique_ptr<Over> stoppedAt(const wchar_t* name, const std::wstring& point) {
    auto o = std::make_unique<Over>(name, ready());
    Fault f([&](const std::wstring& n) { if (n == point) throw Stopped(); });
    CHECK_THROWS_AS(o->open(), Stopped);
    return o;
}

TEST(startover_recreated) {                               // the script makes an empty WinSxS before it waits for the lock
    auto o = stoppedAt(L"startover_recreated", L"swap-old-1");
    fs::create_directories(o->root + L"\\WinSxS");
    CHECK(o->open().empty() && o->finished(fresh()));
    o = stoppedAt(L"startover_recreated", L"swap-old-1");
    putFile(o->root + L"\\WinSxS\\x.dll", "loaded since");
    auto everything = filesUnder(o->root);
    auto problem = o->open();
    CHECK(has(problem, "\\WinSxS ") && has(problem, "somewhere else") && filesUnder(o->root) == everything);
    fs::rename(o->root + L"\\WinSxS", o->root + L"\\elsewhere");
    CHECK(o->open().empty() && o->finished(fresh()));
}

TEST(startover_old_deleted_halfway) {                     // to make room: the new WinSxS must still get its own builds.csv
    auto o = stoppedAt(L"startover_old_deleted", L"swap-new-1");
    fs::remove_all(o->root + L"\\WinSxS_old");
    Held list(o->root + L"\\builds.csv");
    CHECK(has(o->open(), "not finished") && there(o->root + kNewFile));
    list.release();
    CHECK(o->open().empty() && state(o->root) == fresh() && noneOf(o->root, {L"_new"}));
}

// ---- The script makes an empty WinSxS before it waits for the lock: at any moment ----

// That, at the n-th of the points that job reaches (all, or those of one name); then the program goes on, or is killed. Returns false if there are fewer
static bool scriptAt(size_t n, bool kill, const std::wstring& root, const std::wstring& name, const std::function<void()>& job) {
    size_t at = 0;
    Fault f([&](const std::wstring& point) {
        if ((!name.empty() && point != name) || at++ != n) return;
        scriptWaits(root);
        if (kill) throw Stopped();
    });
    try { job(); } catch (const Stopped&) {}
    return at > n;
}

TEST(startover_script_in_swap) {
    for (bool kill : {false, true}) {
        size_t n = 0;
        for (;; n++) {
            Over o(L"startover_script", ready());
            std::string problem;
            if (!scriptAt(n, kill, o.root, L"", [&] { problem = o.open(); })) break;
            CHECK(problem.empty() && (kill || o.finished(fresh())));          // PCs need not wait for another opening
            CHECK(o.open().empty() && o.finished(fresh()));
        }
        CHECK(n >= 7);
    }
}

TEST(startover_script_in_undo) {                          // of the first rename, and of all but the last
    for (auto file : {L"\\_new" + kNewFile, L"\\_new\\builds\\" + namesIn(ready() + L"\\_new\\builds").at(0)})
        for (bool kill : {false, true}) {
            size_t n = 0;
            for (;; n++) {
                Over o(L"startover_script", ready());
                Held reads(o.root + file);
                std::string problem;
                if (!scriptAt(n, kill, o.root, L"swap-back", [&] { problem = o.open(); })) break;
                if (!kill) CHECK(has(problem, "still in place") && o.unfinished(fresh()));
                reads.release();
                CHECK(o.open().empty() && o.finished(fresh()));
            }
            CHECK(n >= 1);
        }
}

// Does what the text says after the words of one route, to the letter: "move these somewhere else: a, b. Then rename a_old to a, b_old to b. ..."
static void follow(const std::wstring& root, const std::string& text, const char* route) {
    if (!has(text, route)) { CHECK(!"route"); return; }
    auto part = text.substr(text.find(route));
    part = part.substr(0, part.find(" Or, "));
    auto elsewhere = freshDir(L"startover_elsewhere");
    static const std::regex list(R"(move these somewhere else: (.*?)\. )"), name(R"([^, ]+)"), renames(R"((\S+) to (WinSxS|builds\.csv|builds)(?=[,.] |[,.]$|$))");
    if (std::smatch m; std::regex_search(part, m, list)) {
        auto names = m[1].str();
        for (std::sregex_iterator it(names.begin(), names.end(), name), end; it != end; ++it) fs::rename(root + L"\\" + wide(it->str()), elsewhere + L"\\" + wide(it->str()));
    }
    for (std::sregex_iterator it(part.begin(), part.end(), renames), end; it != end; ++it) fs::rename(root + L"\\" + wide((*it)[1].str()), root + L"\\" + wide((*it)[2].str()));
}
static const char* const kRestore = "To use it again", *const kBegin = "to begin with an empty source";

TEST(startover_script_new_lost) {                         // an empty WinSxS is not the new source
    for (auto point : {L"swap-old-1", L"swap-new-1", L"swap-old-2", L"swap-new-2", L"swap-new-3"}) {
        auto lost = [&](bool script = true) {
            auto o = stoppedAt(L"startover_script", point);
            fs::rename(o->root + (point == std::wstring(L"swap-old-1") ? L"\\_new\\WinSxS" : L"\\WinSxS"), o->root + L"\\elsewhere");
            if (script) scriptWaits(o->root);
            return o;
        };
        auto o = lost();
        {
            Held held(o->root + L"\\WinSxS_old" + kOldFile.substr(7));
            RepairSource s(o->root, o->p);
            CHECK(has(s.problem, "in use") && message([&] { swapIn(s, o->p); }) != "(no Error)" && there(o->root + L"\\WinSxS_old"));
            scriptWaits(o->root);
        }
        CHECK(o->open().empty() && o->untouched());
        for (auto [script, kill] : {std::pair{true, false}, {true, true}, {false, true}})
            for (size_t n = 0;; n++) {
                o = lost(script);
                if (!scriptAt(n, kill, o->root, L"", [&] { o->open(); })) break;
                CHECK(o->open().empty() && o->untouched());
            }
        for (bool script : {false, true}) {               // while the old one was in use, something came into the place it has to go to
            o = lost(false);
            {
                Held held(o->root + L"\\WinSxS_old" + kOldFile.substr(7));
                CHECK(has(o->open(), "in use"));
            }
            if (script) putFile(o->root + L"\\WinSxS\\x.dll", "loaded since");
            else fs::rename(o->root + L"\\elsewhere", o->root + L"\\WinSxS");
            auto everything = filesUnder(o->root);
            auto problem = o->open();
            CHECK(has(problem, "WinSxS is there") && has(problem, "Move it somewhere else") && problem.find("missing") == problem.npos && filesUnder(o->root) == everything);
            fs::rename(o->root + L"\\WinSxS", o->root + L"\\moved");
            CHECK(o->open().empty() && o->untouched());
        }
        o = lost();                                       // the old one is gone as well: nothing may call this finished
        fs::remove_all(o->root + L"\\WinSxS_old");
        CHECK(has(o->open(), "WinSxS is missing or empty"));
        follow(o->root, o->open(), "If it is lost");
        CHECK(o->open().empty() && state(o->root).empty() && noneOf(o->root, {L"builds_old.csv", L"builds_old", L"_new"}));
    }
}

TEST(startover_store_lost) {                              // the new source is gone: the advice works, and keeps WinSxS and its lists together
    for (int lacks = 0; lacks < 4; lacks++)
        for (std::wstring point : {L"", L"swap-old-1", L"swap-new-1", L"swap-old-2", L"swap-new-2", L"swap-old-3", L"swap-new-3"})                     // "": after the swap
            for (bool empty : {false, true})
                for (auto route : {kRestore, kBegin})
                    for (bool complete : {false, true}) {
                        if (complete && !point.empty()) continue;
                        auto o = lacking(L"startover_store_lost", lacks);
                        bool stopped = false;
                        {
                            Fault f([&](const std::wstring& n) { if (n == point) { stopped = true; throw Stopped(); } });
                            try { CHECK(o->open().empty()); } catch (const Stopped&) {}
                        }
                        if (stopped == point.empty()) continue;                // this one has nothing to rename there
                        fs::remove_all(o->root + L"\\WinSxS");
                        fs::remove_all(o->root + L"\\_new");                   // by hand
                        if (empty) scriptWaits(o->root);
                        if (complete) putFile(o->root + L"\\_new\\complete", "");
                        auto everything = filesUnder(o->root);
                        {
                            RepairSource s(o->root, o->p);
                            CHECK(has(s.problem, "WinSxS is missing or empty") && s.problem.find("elete ") == s.problem.npos);                   // never asks to delete
                            CHECK(message([&] { loadFiles({image200()}, s, o->p); }) == s.problem && message([&] { buildFresh(s, {image200(), {}}, o->p); }) == s.problem);
                            CHECK(message([&] { deleteOld(s, o->p); }) != "(no Error)");
                        }
                        CHECK(filesUnder(o->root) == everything && there(o->root + L"\\WinSxS") == empty);
                        follow(o->root, o->open(), route);
                        CHECK(o->open().empty() && noneOf(o->root, {L"WinSxS_old", L"builds_old.csv", L"builds_old", L"_new"}));
                        auto now = state(o->root);
                        if (lacks > 1 && !now.contains(L"builds.csv")) now[L"builds.csv"] = "";
                        CHECK(route == kRestore ? now == o->before : namesIn(o->root).size() == 1 && namesIn(o->root + L"\\WinSxS").empty());
                    }
}

TEST(startover_store_lost_in_clean_up) {                  // what a clean-up moved away from the lost source must not get into the old one
    static auto image7000 = makeWim(freshDir(L"startover_7000"), L"26200", L"7000", imageFiles(7000)), image8000 = makeWim(freshDir(L"startover_8000"), L"26200", L"8000", imageFiles(8000));
    for (uint32_t keep : {7000, 8000})                    // the old source has 7000: the plan fits its list, or looks damaged
        for (auto point : {L"clean-moved", L"clean-done"})
            for (auto route : {kRestore, kBegin}) {
                Over o(L"startover_lost_clean_up", freshDir(L"startover_nothing"));
                {
                    RepairSource s(o.root, o.p);
                    loadFiles({image7000}, s, o.p);
                    putFile(o.root + L"\\builds.csv", std::regex_replace(textOf(o.root + L"\\builds.csv"), std::regex(R"(\d{4}-\d\d-\d\d \d\d:\d\d)"), "2025-01-01 00:00"));      // not in the same minute as below
                    o.before = state(o.root);
                    CHECK(buildFresh(s, {image8000, {}}, o.p).empty() && swapIn(s, o.p) == SwapResult::Done);
                    loadFiles({image7000}, s, o.p);
                    auto plan = planKeep(indexSource(s, o.p), s.history(), s.family(), {keep});
                    Fault f([&](const std::wstring& n) { if (n == point) throw Stopped(); });
                    CHECK_THROWS_AS(applyKeep(s, plan, {keep}, o.p), Stopped);
                }
                fs::remove_all(o.root + L"\\WinSxS");
                o.warned.clear();
                auto problem = o.open();
                CHECK(has(problem, "WinSxS is missing or empty") && there(o.root + L"\\_removed"));
                follow(o.root, problem, route);
                o.warned.clear();
                CHECK(o.open().empty() && o.warned.empty() && noneOf(o.root, {L"_removed"}));
                CHECK(route == kRestore ? o.untouched() : namesIn(o.root).size() == 1);
            }
}

// ---- What is said, and what must not cost a finished source ----

TEST(startover_bad_patch_later) {                         // the opening that puts the source in place names the patches it lacks
    Over o(L"startover_bad_patch_later");
    putFile(o.root + L"\\bad.cab", "not a cab");
    Held reads(o.root + kOldFile);
    {
        RepairSource s(o.root, o.p);
        CHECK(has(utf8(buildFresh(s, {image200(), {o.root + L"\\bad.cab"}}, o.p)), "bad.cab: ") && swapIn(s, o.p) == SwapResult::InUse);
    }
    reads.release();
    auto waiting = freshDir(L"startover_bad_patch_waiting");
    copyTree(o.root, waiting);
    o.warned.clear();
    CHECK(o.open().empty() && has(utf8(o.warned), "bad.cab: "));
    o.warned.clear();
    CHECK(o.open().empty() && o.warned.empty());
    for (size_t n = 0;; n++) {                            // also after that opening was killed
        Over again(L"startover_bad_patch_later", waiting);
        if (!scriptAt(n, true, again.root, L"", [&] { again.open(); })) { CHECK(n >= 7); break; }
        again.warned.clear();
        CHECK(again.open().empty() && has(utf8(again.warned), "bad.cab: ") && noneOf(again.root, {L"_new"}));
    }
}

TEST(startover_staging_in_use) {                          // a virus scanner holds a file that is of no more use
    Over o(L"startover_staging_in_use");
    std::unique_ptr<Held> held;
    auto hold = [&](const std::wstring& folder) {
        return [&held, file = folder + L"\\_staging\\scanned.txt"](const std::wstring& n) {
            if (n != L"moving" || held) return;
            putFile(file, "x");
            held = std::make_unique<Held>(file);
        };
    };
    {
        RepairSource s(o.root, o.p);
        {
            Fault f(hold(o.root + L"\\_new"));
            CHECK(message([&] { CHECK(buildFresh(s, {image200(), {}}, o.p).empty()); }) == "(no Error)" && held);
        }
        if (!there(o.root + L"\\_new\\complete")) return;
        putFile(o.root + L"\\_new\\_running.lock", "");
        auto built = state(o.root + L"\\_new");
        CHECK(has(message([&] { swapIn(s, o.p); }), "not all of _new could be deleted") && state(o.root) == built);
    }
    auto now = state(o.root);
    CHECK(has(o.open(), "not all of _new could be deleted") && state(o.root) == now);
    held.reset();
    CHECK(o.open().empty() && o.finished(now));
    RepairSource s(o.root, o.p);                          // a normal load: all is in place, so it counts
    {
        Fault f(hold(o.root));
        CHECK(message([&] { loadFiles({image100()}, s, o.p); }) == "(no Error)" && held && s.history().rows().size() == 2);
    }
    held.reset();
    CHECK(message([&] { loadFiles({patch300()}, s, o.p); }) == "(no Error)" && noneOf(o.root, {L"_staging"}));
}

TEST(startover_other_family) {                            // one folder holds one family
    Files files;
    for (auto& [path, content] : imageFiles(1)) files[std::regex_replace(path, std::wregex(L"26100"), L"28000")] = content;
    auto image = makeWim(freshDir(L"startover_28000"), L"28000", L"1500", files);
    {
        Over o(L"startover_other_family");
        {
            RepairSource s(o.root, o.p);
            bool written = false;
            Fault f([&](const std::wstring& n) { written |= n == L"write" || n == L"extracted"; });
            auto text = message([&] { buildFresh(s, {image, {}}, o.p); });
            CHECK(has(text, "26100") && has(text, "separate repair source folder") && !written && o.untouched());
        }
        fs::remove_all(o.root + L"\\_new");
        CHECK(o.open().empty() && o.untouched());
        fs::remove_all(o.root + L"\\WinSxS\\" + comp(L"microsoft-windows-ntdll", 100));         // a damaged source has no known family, and may be replaced
        RepairSource damaged(o.root, o.p);
        CHECK(buildFresh(damaged, {image200(), {}}, o.p).empty() && swapIn(damaged, o.p) == SwapResult::Done);
    }
    Over none(L"startover_other_family", freshDir(L"startover_nothing"));
    RepairSource empty(none.root, none.p);
    CHECK(buildFresh(empty, {image, {}}, none.p).empty() && swapIn(empty, none.p) == SwapResult::Done && empty.family() == 28000);
}

// ---- What is deleted, and what never ----

TEST(startover_unreadable) {                              // the family is unknown because Windows does not let us read: that is no reason to go on
    Over o(L"startover_unreadable");
    RepairSource s(o.root, o.p);
    auto icacls = [&](const std::wstring& args) { return _wsystem((L"icacls.exe \"" + o.root + L"\\WinSxS\" " + args + L" >nul").c_str()) == 0; };
    CHECK(icacls(L"/deny *S-1-1-0:(RD)"));
    auto text = message([&] { buildFresh(s, {image200(), {}}, o.p); });
    CHECK(icacls(L"/remove:d *S-1-1-0"));
    CHECK(has(text, "Cannot read") && o.untouched());
}

TEST(startover_not_complete) {                            // complete alone proves nothing
    auto outside = freshDir(L"startover_outside");
    putFile(outside + L"\\WinSxS\\precious.txt", "x"); putFile(outside + L"\\builds.csv", "x"); putFile(outside + L"\\complete", "");
    auto kept = filesUnder(outside);
    for (int kind = 0; kind < 6; kind++) {
        Over o(L"startover_not_complete", ready());
        auto add = o.root + L"\\_new";
        if (kind == 0) fs::remove(add + L"\\complete");
        if (kind == 1) fs::remove_all(add + L"\\WinSxS");
        if (kind == 2) fs::remove(add + L"\\builds.csv");
        if (kind == 3) { fs::remove_all(add + L"\\WinSxS"); fs::remove(add + L"\\builds.csv"); fs::remove_all(add + L"\\builds"); }
        if (kind == 4) fs::remove(add + L"\\complete");
        if (kind == 5) fs::remove_all(add);
        if (kind >= 4) CHECK(_wsystem((L"mklink /J \"" + add + (kind == 4 ? L"\\link" : L"") + L"\" \"" + outside + L"\" >nul").c_str()) == 0);
        {
            RepairSource s(o.root, o.p);
            CHECK(s.problem.empty() && o.untouched());
            CHECK(has(message([&] { swapIn(s, o.p); }), "no finished new source"));
        }
        CHECK(filesUnder(outside) == kept);
    }
}

TEST(startover_link_lost) {                               // _new is a link to something that looks like a lost swap
    auto outside = freshDir(L"startover_outside");
    putFile(outside + L"\\swapping", ""); putFile(outside + L"\\builds.csv", "x");
    Over o(L"startover_link_lost");
    fs::rename(o.root + L"\\WinSxS", o.root + L"\\WinSxS_old");
    CHECK(_wsystem((L"mklink /J \"" + o.root + L"\\_new\" \"" + outside + L"\" >nul").c_str()) == 0);
    CHECK(has(o.open(), "WinSxS is missing or empty") && filesUnder(outside).size() == 2 && namesIn(outside).size() == 2);
}

TEST(startover_half_deleted) {                            // complete cannot be written to disk, and the program stops while it deletes _new
    Over o(L"startover_half_deleted");
    {
        RepairSource s(o.root, o.p);
        Fault f([&](const std::wstring& n) {
            if (n == L"flushed" && there(o.root + L"\\_new\\complete.tmp")) throw Error("disk");
            if (n == L"new-deleting") throw Stopped();
        });
        CHECK(message([&] { buildFresh(s, {image200(), {}}, o.p); }) == "disk" && there(o.root + L"\\_new\\WinSxS"));
    }
    CHECK(o.open().empty() && o.untouched());
}

TEST(startover_no_store) {                                // without WinSxS nothing is deleted, and no empty one is made in its place
    for (auto left : {L"_new", L"_removed"}) {
        Over o(L"startover_no_store");
        putFile(o.root + L"\\" + left + L"\\" + comp(L"a", 100) + L"\\a.dll", "x");
        fs::rename(o.root + L"\\WinSxS", o.root + L"\\WinSxS_old");
        auto everything = filesUnder(o.root);
        auto problem = o.open();
        CHECK(has(problem, "WinSxS is missing") && filesUnder(o.root) == everything && noneOf(o.root, {L"WinSxS"}));
        fs::rename(o.root + L"\\WinSxS_old", o.root + L"\\WinSxS");
        CHECK(o.open().empty() && there(o.root + kOldFile) && noneOf(o.root, {left}));
    }
}

TEST(startover_new_lost) {                                // the new one disappears during the swap: the old one is back, with its own lists
    for (auto point : {L"swap-old-1", L"swap-new-1", L"swap-old-2", L"swap-new-2", L"swap-new-3"}) {
        auto o = stoppedAt(L"startover_new_lost", point);
        fs::rename(o->root + (point == std::wstring(L"swap-old-1") ? L"\\_new\\WinSxS" : L"\\WinSxS"), o->root + L"\\elsewhere");
        {
            Held held(o->root + L"\\WinSxS_old" + kOldFile.substr(7));                  // it cannot go back yet
            auto problem = o->open();                     // must not ask for a rename by hand: it would get the new lists
            CHECK(has(problem, "in use") && problem.find("Put it back") == problem.npos && there(o->root + L"\\WinSxS_old") && !there(o->root + L"\\WinSxS"));
        }
        CHECK(o->open().empty() && o->untouched());
    }
    Over o(L"startover_new_lost", ready());               // while the program is at it
    {
        Fault f([&](const std::wstring& n) { if (n == L"swap-old-1") fs::rename(o.root + L"\\_new\\WinSxS", o.root + L"\\elsewhere"); });
        RepairSource s(o.root, o.p);
        CHECK(has(s.problem, "still in place") && s.problem.find("in use") == s.problem.npos && state(o.root) == o.before);
    }
    CHECK(o.open().empty() && o.untouched());
}

TEST(startover_delete_old) {
    auto outside = freshDir(L"startover_outside");
    putFile(outside + L"\\precious.txt", "x");
    auto link = [&](const std::wstring& at) { CHECK(_wsystem((L"mklink /J \"" + at + L"\" \"" + outside + L"\" >nul").c_str()) == 0); };
    Over o(L"startover_delete_old", ready());
    RepairSource s(o.root, o.p);
    link(o.root + L"\\WinSxS_old\\" + comp(L"a", 100) + L"\\link");
    SetFileAttributesW((o.root + L"\\WinSxS_old\\Catalogs\\100.cat").c_str(), FILE_ATTRIBUTE_READONLY);
    size_t steps = 0;
    o.p.step = [&](const std::wstring&, uint64_t, uint64_t) { steps++; };
    {
        Fault f([&](const std::wstring& n) { if (n == L"old-deleting") throw Stopped(); });
        CHECK_THROWS_AS(deleteOld(s, o.p), Stopped);
    }
    deleteOld(s, o.p);
    CHECK(steps > 1 && state(o.root) == fresh() && noneOf(o.root, {L"WinSxS_old", L"builds_old.csv", L"builds_old"}) && there(outside + L"\\precious.txt"));
    link(o.root + L"\\WinSxS_old");
    deleteOld(s, o.p);
    CHECK(noneOf(o.root, {L"WinSxS_old"}) && there(outside + L"\\precious.txt"));
    deleteOld(s, o.p);                                    // nothing there: no error
}

TEST(startover_old_is_needed) {                           // the old one stays while it may be the only good one
    Over o(L"startover_old_needed", ready());
    RepairSource s(o.root, o.p);
    auto refused = [&] { return message([&] { deleteOld(s, o.p); }) != "(no Error)" && state(o.root, true) == o.before; };
    fs::rename(o.root + L"\\WinSxS", o.root + L"\\elsewhere");
    CHECK(refused());
    fs::create_directories(o.root + L"\\WinSxS");
    CHECK(refused());
    fs::remove(o.root + L"\\WinSxS");
    fs::rename(o.root + L"\\elsewhere", o.root + L"\\WinSxS");
    for (auto left : {L"\\_removed\\plan.txt", L"\\_new\\swapping"}) {
        putFile(o.root + left, "");
        CHECK(refused());
        fs::remove_all(fs::path(o.root + left).parent_path());
    }
    CHECK(!refused());
}

TEST(startover_not_during_clean_up) {
    Over o(L"startover_not_during_clean_up");
    RepairSource s(o.root, o.p);
    putFile(o.root + L"\\_removed\\plan.txt", "");        // since this was opened
    CHECK(has(message([&] { buildFresh(s, {image200(), {}}, o.p); }), "clean-up") && noneOf(o.root, {L"_new"}));
    putFile(o.root + L"\\_new\\complete", "");
    CHECK(has(message([&] { swapIn(s, o.p); }), "clean-up"));
    fs::remove_all(o.root + L"\\_removed");
    CleanPlan plan;
    CHECK(has(message([&] { applyKeep(s, plan, {100}, o.p); }), "_new") && has(message([&] { indexSource(s, o.p); }), "_new") && state(o.root) == o.before);
}
