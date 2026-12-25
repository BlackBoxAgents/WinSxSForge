#include <regex>
#include "test.h"
#include "model.h"
#include <windows.h>
#include <algorithm>
using namespace forge;

static std::string fixture(const char* name) {
    std::wstring path = wide(FIXTURE_DIR) + L"\\" + wide(name);
    std::ranges::replace(path, L'/', L'\\');
    auto d = readFile(path);
    return {d.begin(), d.end()};
}
static bool has(const std::wstring& text, const wchar_t* part) { if (text.find(part) != text.npos) return true; printf("  got: %s\n", utf8(text).c_str()); return false; }

static const std::wstring kShaMonth = L"12637B67905A4D601A280F931A21D959228A4666AD6753BEEECAB12F93FFC524";      // KB5143579
static const std::wstring kShaCheckpoint = L"819632610A101AF11C72907FB13FF05B5FB4222C0E263EE9A03BCC1D1D5F26A4";  // KB5043080
static Row row(const wchar_t* build, const wchar_t* edition, const std::wstring& id, uint64_t added = 1, uint64_t skipped = 0) {
    return {build, edition, L"2026-12-15 13:54", added, 0, skipped, L"1", L"D:\\x", id};
}
static Model source() {                                   // images 9974 and 10248
    Model m;
    m.folder = L"D:\\RS"; m.empty = false; m.family = 26100; m.levels = {10248, 9974}; m.ticked = {10248, 9974};
    rowsRead(m, {row(L"26200.9974", L"Professional", L"0x1/1"), row(L"26300.10248", L"Professional", L"0x2/1")});
    return m;
}
static CatalogEntry entry(const wchar_t* kb, uint32_t ubr, const char* date = "2026-12-10", bool preview = false, bool dotnet = false) {
    return {"id-" + utf8(kb), L"2026-12 Cumulative Update (" + std::wstring(kb) + L")", kb, date, 5339966907, ubr, preview, dotnet};
}
static std::vector<CatalogFile> monthFiles() { return parseDownloadDialog(fixture("dialog-KB5143579.html")); }    // KB5043080, then KB5143579
static Model withMonth(Model m) {                         // KB5143579 found and ticked
    m.patches.push_back({entry(L"KB5143579", 10251)});
    tick(m, 0, true);
    applyFiles(m, 0, monthFiles());
    return m;
}
static PatchRow local(const wchar_t* file) { PatchRow r; r.localFile = file; r.ticked = true; r.byHand = true; return r; }

TEST(view_empty) {
    Model m;
    CHECK(!viewOf(m).start && has(viewOf(m).why, L"folder"));                // none chosen yet
    CHECK(!viewOf(m).addOnly && !viewOf(m).keep && !viewOf(m).startOver);
    m.folder = L"D:\\RS";
    auto v = viewOf(m);
    CHECK(!v.addOnly && !v.keep && v.startOver && !v.start && has(v.why, L"ISO") && modeOf(m) == Mode::StartOver);
    CHECK(!v.month && has(v.whyMonth, L"ISO"));
    m.image = L"D:\\x.iso"; m.imageFamily = 26100; m.imageLevel = 10248;
    v = viewOf(m);
    CHECK(v.start && v.why.empty() && v.month && v.whyMonth.empty());
    m.unopened = true;                                    // another folder was typed: what is shown is not what would be changed
    v = viewOf(m);
    CHECK(!v.start && !v.startOver && has(v.why, L"Open"));
}

TEST(view_existing) {
    auto m = source();
    auto v = viewOf(m);
    CHECK(v.addOnly && v.keep && v.startOver && !v.start && has(v.why, L"Tick a patch") && v.month);
    m.patches = {local(L"D:\\a.msu")};
    CHECK(viewOf(m).start && viewOf(m).why.empty());
    m.mode = Mode::KeepBuilds;
    m.patches.clear();
    CHECK(viewOf(m).start);                               // a clean-up needs no patch
    m.ticked.clear();
    CHECK(!viewOf(m).start && has(viewOf(m).why, L"build"));
    m.mode = Mode::StartOver;
    CHECK(!viewOf(m).start && has(viewOf(m).why, L"ISO"));
    m.image = L"D:\\x.iso";
    CHECK(viewOf(m).start);
    m.levels.clear(); m.mode = Mode::AddOnly;
    CHECK(!viewOf(m).keep && has(viewOf(m).whyKeep, L"builds.csv") && viewOf(m).addOnly);
    m.listProblem = L"Cannot open D:\\RS\\builds.csv";
    CHECK(!viewOf(m).keep && has(viewOf(m).whyKeep, L"cannot be read"));
}

TEST(view_busy) {
    auto m = withMonth(source());
    m.busy = true; m.oldStore = true;
    auto v = viewOf(m);
    CHECK(!v.addOnly && !v.keep && !v.startOver && !v.start && !v.month && !v.deleteOld);
}

TEST(view_problem) {
    auto m = withMonth(source());
    m.problem = L"The old repair source is still in place.";
    auto v = viewOf(m);
    CHECK(!v.addOnly && !v.keep && !v.startOver && !v.start && !v.why.empty());
    m.problem.clear();
    m.familyProblem = L"This folder holds two Windows families";      // only a new source helps
    v = viewOf(m);
    CHECK(!v.addOnly && !v.keep && v.startOver && !v.start && !v.why.empty());
    m.mode = Mode::StartOver; m.image = L"D:\\x.iso"; m.imageFamily = 26100;
    CHECK(viewOf(m).start);
}

TEST(view_old_source) {
    auto m = source();
    m.mode = Mode::StartOver; m.image = L"D:\\x.iso";
    CHECK(!viewOf(m).deleteOld);
    m.oldStore = true;
    auto v = viewOf(m);
    CHECK(v.deleteOld && !v.startOver && !v.start && has(v.why, L"old source") && has(v.whyStartOver, L"Delete the old source"));
    m.oldStore = false; m.oldLists = true;                // maybe the right lists of this source
    v = viewOf(m);
    CHECK(v.deleteOld && !v.startOver && !v.start && has(v.whyStartOver, L"builds_old") && v.whyStartOver.find(L"Delete") == std::wstring::npos);
    m.mode = Mode::AddOnly;
    m.patches = {local(L"D:\\a.msu")};
    CHECK(viewOf(m).start);
    m.problem = L"x";                                     // the old one may be needed
    CHECK(!viewOf(m).deleteOld);
}

TEST(view_files_not_known_yet) {
    auto m = source();
    m.patches.push_back({entry(L"KB5143579", 10251)});
    tick(m, 0, true);
    CHECK(waitsForFiles(m.patches[0]) && !viewOf(m).start && has(viewOf(m).why, L"catalog"));
    applyFiles(m, 0, monthFiles());
    CHECK(!waitsForFiles(m.patches[0]) && viewOf(m).start);
}

TEST(view_month_family) {
    auto m = source();
    m.family = 29500;
    CHECK(!viewOf(m).month && has(viewOf(m).whyMonth, L"29500"));      // no version names for it
    m.family = 28000;
    CHECK(viewOf(m).month && searchFamily(m) == 28000);
    m.family = 0; m.empty = true; m.imageFamily = 26100;
    CHECK(viewOf(m).month && searchFamily(m) == 26100);
    m = source();
    m.unopened = true;                                    // the family is that of another folder
    CHECK(!viewOf(m).month && has(viewOf(m).whyMonth, L"open the folder"));
    CHECK(!viewOf(Model()).month && has(viewOf(Model()).whyMonth, L"open the folder"));
    m = source();
    m.family = 0; m.problem = L"x";                       // no image can be chosen
    CHECK(!viewOf(m).month && !has(viewOf(m).whyMonth, L"ISO") && has(viewOf(m).whyMonth, L"see above"));
}

TEST(loaded_local_file) {                                 // one that gets loaded loses its tick, also if another file beside it fails
    auto m = source();
    addLocal(m, {L"C:\\x\\a-kb5000001.msu", L"C:\\x\\bad.msu"});
    auto rows = m.rows;
    rows.push_back(row(L"10.0.1.1", L"KB5000001", L"01"));
    rowsRead(m, rows);
    refresh(m);
    CHECK(!m.patches[0].ticked && !m.patches[0].loadedOn.empty() && m.patches[1].ticked);
    addLocal(m, {L"C:\\x\\a-kb5000001.msu", L"C:\\y\\a-kb5000001.msu"});            // chosen although it is loaded: that stays
    refresh(m);
    CHECK(m.patches[0].ticked && m.patches[2].ticked && !m.patches[2].loadedOn.empty());
}

TEST(needed_patch) {
    auto m = withMonth(source());
    CHECK(m.patches.size() == 2 && m.patches[0].ticked && m.patches[0].loadedOn.empty());
    CHECK(m.patches[1].needed && m.patches[1].ticked && m.patches[1].entry.kb == L"KB5043080" && m.patches[1].files.size() == 1 && has(titleOf(m.patches[1]), L"needed by the patches above"));
    auto order = orderOf(m);
    CHECK(order.downloads.size() == 2 && order.files.empty() && order.mode == Mode::AddOnly);
    tick(m, 1, false);                          // the user does not want it: that stays
    refresh(m);
    CHECK(m.patches.size() == 2 && !m.patches[1].ticked && orderOf(m).downloads.size() == 1);
    tick(m, 0, false);
    refresh(m);
    CHECK(m.patches.size() == 1 && orderOf(m).downloads.empty());
    tick(m, 0, true);
    refresh(m);
    CHECK(m.patches.size() == 2 && !m.patches[1].ticked);                     // also after it was gone for a while
    tick(m, 1, true);
    refresh(m);
    CHECK(m.patches[1].ticked && orderOf(m).downloads.size() == 2);
    auto loaded = source();
    loaded.rows.push_back(row(L"26100.1742", L"KB5043080", kShaCheckpoint));
    CHECK(withMonth(loaded).patches.size() == 1);
    loaded.rows.back() = row(L"26100.1742", L"KB5043080", kShaCheckpoint, 5, 59);             // it left files out, and something was added since
    loaded.rows.push_back(row(L"10.0.1.1", L"KB1", L"01"));
    loaded = withMonth(loaded);
    CHECK(loaded.patches.size() == 2 && loaded.patches[1].ticked && has(stateOf(loaded.patches[1]), L"left out"));
    auto other = source();                                // the same KB with another hash is another file
    other.rows.push_back(row(L"26100.1742", L"KB5043080", L"00"));
    CHECK(withMonth(other).patches.size() == 2);
    auto onDisk = source();                               // the same file was added by hand
    onDisk.patches = {{entry(L"KB5143579", 10251)}, local((L"D:\\Down\\" + monthFiles()[0].name).c_str())};
    tick(onDisk, 0, true);
    applyFiles(onDisk, 0, monthFiles());
    CHECK(onDisk.patches.size() == 2);
}

TEST(needed_patch_once) {                                 // two patches need it, or it was found as well
    auto m = withMonth(source());
    addFound(m, {entry(L"KB5143900", 10260), entry(L"KB5043080", 1742)});
    auto at = std::ranges::find(m.patches, std::wstring(L"KB5143900"), [](auto& p) { return p.entry.kb; }) - m.patches.begin();
    auto files = monthFiles();
    files[1].name = L"windows11.0-kb5143900-x64_1.msu"; files[1].sha256 = "AA";
    applyFiles(m, at, files);
    CHECK(std::ranges::count_if(m.patches, [](auto& p) { return p.needed; }) == 1 && orderOf(m).downloads.size() == 3);
    auto own = std::ranges::find_if(m.patches, [](auto& p) { return p.entry.kb == L"KB5043080" && !p.needed; });
    tick(m, own - m.patches.begin(), true);
    applyFiles(m, own - m.patches.begin(), {monthFiles()[0]});
    CHECK(std::ranges::none_of(m.patches, [](auto& p) { return p.needed; }) && orderOf(m).downloads.size() == 3);
}

TEST(loaded_by_number_then_by_hash) {
    auto m = source();
    m.rows.push_back(row(L"26100.10251", L"KB5143579", kShaMonth));
    m.levels = {10251, 10248, 9974}; m.ticked = {10251, 10248, 9974};
    addFound(m, {entry(L"KB5143579", 10251)});
    CHECK(!m.patches[0].ticked && has(m.patches[0].loadedOn, L"2026-12-15") && has(stateOf(m.patches[0]), L"loaded") && m.patches[0].files.empty());
    tick(m, 0, true);                                      // the user wants it all the same: the hash decides
    applyFiles(m, 0, monthFiles());
    CHECK(!m.patches[0].ticked && has(m.patches[0].loadedOn, L"2026-12-15") && m.patches.size() == 1);
    m.rows.back().id = L"00";                             // Microsoft replaced the file under the same number
    refresh(m);
    CHECK(m.patches[0].loadedOn.empty());
    // It left files out, and something was added since: worth another try, as the script does
    m.rows.back() = row(L"26100.10251", L"KB5143579", kShaMonth, 5, 64);
    refresh(m);
    CHECK(!m.patches[0].loadedOn.empty() && !m.patches[0].again);
    m.rows.push_back(row(L"10.0.1.1", L"KB1", L"01"));
    refresh(m);
    CHECK(m.patches[0].loadedOn.empty() && m.patches[0].again && has(stateOf(m.patches[0]), L"left out"));
    tick(m, 0, true);
    refresh(m);
    CHECK(m.patches[0].ticked && orderOf(m).downloads.size() == 2);
}

TEST(loaded_counts_for_the_mode) {
    auto base = source();
    base.rows.push_back(row(L"26100.1742", L"KB5043080", kShaCheckpoint));
    base.rows.push_back(row(L"26100.10251", L"KB5143579", kShaMonth));
    base.levels = {10251, 10248, 9974}; base.ticked = {10251, 10248, 9974};
    base.patches.push_back({entry(L"KB5143579", 10251)});
    base.patches[0].files = monthFiles();
    auto m = base;
    refresh(m);
    CHECK(!m.patches[0].loadedOn.empty());
    m.mode = Mode::StartOver;                             // nothing of the old source is in the new one
    refresh(m);
    CHECK(m.patches[0].loadedOn.empty());
    tick(m, 0, true);
    refresh(m);
    CHECK(m.patches.size() == 2 && m.patches[1].needed && m.patches[1].ticked);
    m.mode = Mode::AddOnly;
    refresh(m);
    CHECK(m.patches.size() == 1 && !m.patches[0].ticked && !m.patches[0].loadedOn.empty());
    m.mode = Mode::KeepBuilds;
    m.ticked = {10248};                                   // the row of 10251 goes; the checkpoint always stays
    refresh(m);
    CHECK(m.patches[0].loadedOn.empty());
    tick(m, 0, true);
    refresh(m);
    CHECK(m.patches.size() == 1 && m.patches[0].ticked && orderOf(m).keep == std::set<uint32_t>{10248});
    m.ticked = {10251};
    refresh(m);
    CHECK(!m.patches[0].loadedOn.empty() && !m.patches[0].ticked);
    m.empty = true;                                       // builds.csv without a source: nothing is loaded
    refresh(m);
    CHECK(m.patches[0].loadedOn.empty());
}

TEST(found_patches) {
    auto m = source();
    addFound(m, {entry(L"KB9", 10300, "2026-12-20", true), entry(L"KB5143579", 10251), entry(L"KB7", 0, "2026-12-09", false, true), entry(L"KB6", 9974, "2026-11-12")});
    auto ticked = [&] { std::wstring s; for (auto& p : m.patches) if (p.ticked) s += p.entry.kb + L" "; return s; };
    CHECK(ticked() == L"KB5143579 KB7 ");                 // not the preview, and not one the images already cover
    CHECK(has(stateOf(m.patches[0]), L"preview"));
    tick(m, 2, false);
    addLocal(m, {L"D:\\windows11.0-kb5143579-x64_1.msu", L"D:\\windows11.0-kb5143579-x64_1.msu", L"D:\\My.ISO"});
    CHECK(m.patches.size() == 6 && m.patches[4].entry.kb == L"KB5143579" && m.patches[5].entry.kb.empty() && m.patches[5].ticked && titleOf(m.patches[5]) == L"My.ISO");
    addLocal(m, {L"d:\\my.iso"});
    CHECK(m.patches.size() == 6);
    addFound(m, {entry(L"KB5143579", 10251), entry(L"KB12", 10400, "2027-01-14")});
    CHECK(m.patches.size() == 4 && m.patches[0].entry.kb == L"KB12" && m.patches[1].entry.kb == L"KB5143579" && !m.patches[1].ticked && !m.patches[2].localFile.empty());
    CHECK(orderOf(m).files.size() == 2);
    Model fresh;                                          // in an empty folder the image counts
    fresh.folder = L"D:\\RS"; fresh.image = L"D:\\x.iso"; fresh.imageFamily = 26100; fresh.imageLevel = 10248;
    addFound(fresh, {entry(L"KB5143579", 10251), entry(L"KB6", 9974)});
    CHECK(fresh.patches[0].ticked && !fresh.patches[1].ticked && orderOf(fresh).empty && orderOf(fresh).mode == Mode::StartOver);
}

static std::wstring tickedIn(const Model& m) { std::wstring s; for (auto& p : m.patches) if (p.ticked) s += p.entry.kb + (p.localFile.empty() ? L" " : L"(file) "); return s; }

TEST(ticks_survive_a_mode_change) {
    auto m = source();
    m.rows.push_back(row(L"26200.10251", L"KB5143579", kShaMonth));
    m.levels = {10251, 10248, 9974}; m.ticked = {10251, 10248, 9974};
    addFound(m, {entry(L"KB12", 10400, "2027-01-14"), entry(L"KB13", 10300, "2026-12-20", true), entry(L"KB5143579", 10251)});
    auto& files = m.patches[2].files;
    files = {monthFiles()[1]};
    CHECK(tickedIn(m) == L"KB12 ");
    tick(m, 0, false); tick(m, 1, true); tick(m, 2, true);                    // against all that the rules say
    refresh(m);
    CHECK(tickedIn(m) == L"KB13 ");                       // KB5143579 is loaded for certain, so it is not downloaded for nothing
    m.mode = Mode::StartOver; m.image = L"D:\\x.iso"; m.imageFamily = 26100; m.imageLevel = 9974;
    refresh(m);
    CHECK(tickedIn(m) == L"KB13 KB5143579 ");             // the new source does not have it
    m.mode = Mode::AddOnly;
    refresh(m);
    CHECK(tickedIn(m) == L"KB13 ");
    m.mode = Mode::StartOver;
    refresh(m);
    CHECK(tickedIn(m) == L"KB13 KB5143579 ");
}

TEST(ticks_follow_the_image) {                            // found for the old source, then start over is chosen: the image decides
    auto m = source();                                    // newest 10248
    m.rows.push_back(row(L"10.0.1.1", L"KB7", L"01"));
    addFound(m, {entry(L"KB5143579", 10251), entry(L"KB7", 0, "2026-12-09", false, true), entry(L"KB6", 10240, "2026-11-12"), entry(L"KB5", 9974, "2026-10-12")});
    CHECK(tickedIn(m) == L"KB5143579 ");
    m.mode = Mode::StartOver;
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 ");                  // no image yet: nothing to decide by
    m.image = L"D:\\x.iso"; m.imageFamily = 26100; m.imageLevel = 9974;
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 KB7 KB6 ");
    m.image = L"D:\\y.iso"; m.imageLevel = 10251;
    refresh(m);
    CHECK(tickedIn(m) == L"KB7 ");
    m.mode = Mode::AddOnly;
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 ");
    m.mode = Mode::KeepBuilds; m.ticked = {9974};         // a build that shall go is not loaded anew
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 ");
    addFound(m, {entry(L"KB5143579", 10251), entry(L"KB6", 10240, "2026-11-12")});
    CHECK(tickedIn(m) == L"KB5143579 ");
}

TEST(ticks_stay_when_one_of_several_failed) {             // the newest got loaded, an older one did not
    auto m = source();
    addFound(m, {entry(L"KB12", 10400), entry(L"KB11", 10300)});
    auto rows = m.rows;
    rows.push_back(row(L"26200.10400", L"KB12", L"AB"));
    m.patches[0].files = {{L"", L"kb12.msu", "AB", ""}};
    rowsRead(m, rows); m.levels = {10400, 10248, 9974};
    refresh(m);
    CHECK(tickedIn(m) == L"KB11 ");
}

// Loaded in this session, then its build is dropped: the same Start must not load back what it removes. Only a new tick by the user does that
TEST(loaded_is_not_ticked_again) {
    auto later = [](const wchar_t* kb, uint32_t ubr, const wchar_t* at) { auto r = row((L"26200." + std::to_wstring(ubr)).c_str(), kb, kb); r.loaded = at; return r; };
    for (bool before : {true, false}) for (bool hand : {false, true}) {       // the search before or after the load; ticked by the rules or by hand
        printf("  search %s the load, ticked by %s\n", before ? "before" : "after", hand ? "hand" : "the rules");
        auto m = source();
        std::vector<CatalogEntry> found = {entry(L"KB12", 10400, "2027-01-14"), entry(L"KB11", 10300, "2027-01-02")};
        auto search = [&] { addFound(m, found); for (auto& p : m.patches) if (p.files.empty()) p.files = {{L"", p.entry.kb + L".msu", utf8(p.entry.kb), ""}}; refresh(m); };
        if (before) search();
        if (before && hand) { tick(m, 0, true); tick(m, 1, true); refresh(m); }
        auto rows = m.rows;
        rows.push_back(later(L"KB12", 10400, L"2027-01-15 09:00"));
        rows.push_back(later(L"KB11", 10300, L"2027-01-15 09:30"));
        rowsRead(m, rows); m.levels = {10400, 10300, 10248, 9974}; m.ticked = {10400, 10300, 10248, 9974};
        refresh(m);
        if (!before) search();
        CHECK(tickedIn(m) == L"");
        m.mode = Mode::KeepBuilds; m.ticked = {10248, 9974};
        refresh(m);
        CHECK(tickedIn(m) == L"" && orderOf(m).downloads.empty() && orderOf(m).back.empty());
        // By hand it is wanted, and the order says that the build comes back
        tick(m, 1, true); refresh(m);
        CHECK(tickedIn(m) == L"KB11 " && orderOf(m).downloads.size() == 1 && orderOf(m).back == std::vector<std::wstring>{L"KB11 (build 10300)"});
        rows.erase(rows.end() - 2, rows.end());
        rows.push_back(later(L"KB11", 10300, L"2027-01-15 10:00"));
        rowsRead(m, rows); m.levels = {10300, 10248, 9974}; m.ticked = {10300, 10248, 9974}; m.mode = Mode::AddOnly;
        refresh(m);
        CHECK(tickedIn(m) == L"");                        // loaded again, so this tick is used up too
        // The clean-up alone: nothing comes back, also not with a new search or another mode
        rows.pop_back();
        rowsRead(m, rows); m.levels = {10248, 9974}; m.ticked = {10248, 9974};
        refresh(m);
        CHECK(tickedIn(m) == L"" && orderOf(m).downloads.empty());
        addFound(m, found);
        CHECK(tickedIn(m) == L"");
        m.mode = Mode::StartOver; m.image = L"D:\\x.iso"; m.imageFamily = 26100; m.imageLevel = 9974;
        refresh(m);
        CHECK(tickedIn(m) == L"KB12 KB11 ");              // the new source will not have them
        m.mode = Mode::AddOnly;
        refresh(m);
        CHECK(tickedIn(m) == L"");
        tick(m, 0, true); refresh(m);
        CHECK(tickedIn(m) == L"KB12 ");
        m.mode = Mode::AddOnly; tick(m, 0, false);
        m.patches[0].byHand.reset();
        rowsRead(m, {row(L"26200.9974", L"Professional", L"0x1/1")}, true);   // a start over: this source never had them
        refresh(m);
        CHECK(tickedIn(m) == L"KB12 KB11 ");
    }
}

TEST(loaded_is_not_ticked_again_needed) {                 // the checkpoint comes and goes with the patch that needs it
    for (bool hand : {false, true}) {
        auto m = source();
        addFound(m, {entry(L"KB5143579", 10251)});
        if (hand) tick(m, 0, true);
        applyFiles(m, 0, monthFiles());
        CHECK(m.patches.size() == 2 && orderOf(m).downloads.size() == 2);
        auto rows = m.rows;
        rows.push_back(row(L"26100.1742", L"KB5043080", kShaCheckpoint));
        rows.push_back(row(L"26200.10251", L"KB5143579", kShaMonth));
        rowsRead(m, rows); m.levels = {10251, 10248, 9974}; m.mode = Mode::KeepBuilds; m.ticked = {10248, 9974};
        refresh(m);
        CHECK(m.patches.size() == 1 && tickedIn(m) == L"" && orderOf(m).downloads.empty());
        tick(m, 0, true); refresh(m);
        CHECK(m.patches.size() == 1 && orderOf(m).downloads.size() == 1);     // the checkpoint always stays, so it is not needed again
        rows.erase(rows.end() - 2); rows[2].loaded = L"2027-01-15 09:00"; rows[2].id = kShaMonth;
        tick(m, 0, false); m.patches[0].byHand.reset();
        rowsRead(m, {m.rows[0], m.rows[1]}); m.levels = {10248, 9974};        // both are gone
        refresh(m);
        CHECK(m.patches.size() == 1 && tickedIn(m) == L"");
        tick(m, 0, true); refresh(m);
        CHECK(m.patches.size() == 2 && orderOf(m).downloads.size() == 2);     // now it is
    }
}

TEST(build_of_an_image_is_not_ticked_again) {             // the build came with an image, so no row names the patch
    auto m = source();
    m.mode = Mode::KeepBuilds; m.ticked = {9974};
    addFound(m, {entry(L"KB5143579", 10248)});
    CHECK(tickedIn(m) == L"");
    rowsRead(m, {m.rows[0]}); m.levels = {9974}; m.mode = Mode::AddOnly;      // the clean-up
    refresh(m);
    CHECK(tickedIn(m) == L"");
    m.patches.clear();
    addFound(m, {entry(L"KB5143579", 10248), entry(L"KB7", 10252)});
    CHECK(tickedIn(m) == L"KB7 ");
}

TEST(loaded_keeps_the_ticks_for_start_over) {             // loaded into the old source by another program, and the folder opened again: the new one needs it all the same
    auto m = source();
    addFound(m, {entry(L"KB12", 10400)});
    m.mode = Mode::StartOver; m.image = L"D:\\x.iso"; m.imageFamily = 26100; m.imageLevel = 9974;
    refresh(m);
    CHECK(tickedIn(m) == L"KB12 ");
    auto rows = m.rows; rows.push_back(row(L"26200.10400", L"KB12", L"KB12"));
    rowsRead(m, rows); refresh(m);
    CHECK(tickedIn(m) == L"KB12 ");
}

TEST(loaded_again_in_the_same_minute) {                   // the row looks like the old one, so only the result of Start tells
    auto m = source();
    addFound(m, {entry(L"KB12", 10400)});
    auto rows = m.rows; rows.push_back(row(L"26200.10400", L"KB12", L"KB12"));
    rowsRead(m, rows); m.levels = {10400, 10248, 9974}; m.mode = Mode::KeepBuilds; m.ticked = {10248, 9974};
    tick(m, 0, true); refresh(m);
    CHECK(tickedIn(m) == L"KB12 ");
    allLoaded(m); rowsRead(m, rows); refresh(m);
    CHECK(tickedIn(m) == L"");
}

TEST(order_names_what_comes_back) {                       // files from disk too, and a patch of a build that came with an image
    auto m = source();
    addFound(m, {entry(L"KB6", 9974, "2026-11-12")});
    addLocal(m, {L"D:\\x", L"D:\\windows11.0-kb5000001-x64_1.msu"});          // D:\x: the image of both builds
    m.rows.push_back(row(L"10.0.1.1", L"KB5000001", L"01"));                  // .NET belongs to no build
    m.mode = Mode::KeepBuilds; m.ticked = {10248};
    tick(m, 0, true); refresh(m);
    CHECK((orderOf(m).back == std::vector<std::wstring>{L"KB6 (build 9974)", L"x (build 9974)"}));
    m.mode = Mode::AddOnly; refresh(m);
    CHECK(orderOf(m).back.empty());
}

TEST(local_file_stays_through_modes) {                    // it is loaded already and was chosen all the same
    auto m = source();
    m.rows.push_back(row(L"10.0.1.1", L"KB5000001", L"01"));
    addLocal(m, {L"C:\\x\\a-kb5000001.msu"});
    for (auto mode : {Mode::StartOver, Mode::AddOnly, Mode::KeepBuilds, Mode::AddOnly}) {
        m.mode = mode;
        refresh(m);
        CHECK(m.patches[0].ticked);
    }
    auto rows = m.rows;
    rows.back().loaded = L"2026-12-17 09:00";             // now it was loaded again
    rowsRead(m, rows);
    refresh(m);
    CHECK(!m.patches[0].ticked);
}

TEST(unticked_stays_after_a_search) {                     // a needed one, and one that was found
    auto m = withMonth(source());
    tick(m, 1, false);
    refresh(m);
    addFound(m, {entry(L"KB12", 10400, "2027-01-14")});
    auto needed = std::ranges::find_if(m.patches, [](auto& p) { return p.needed; });
    CHECK(needed != m.patches.end() && !needed->ticked);
    tick(m, 0, false);
    refresh(m);
    addFound(m, {entry(L"KB12", 10400, "2027-01-14"), entry(L"KB11", 10300, "2027-01-02")});
    CHECK(tickedIn(m) == L"KB11 KB5143579 ");
}

TEST(added_from_disk_is_not_downloaded) {                 // before or after the search
    auto m = source();
    addLocal(m, {L"D:\\windows11.0-kb5143579-x64_1.msu"});
    addFound(m, {entry(L"KB5143579", 10251), entry(L"KB12", 10400, "2027-01-14")});
    CHECK(tickedIn(m) == L"KB12 KB5143579(file) " && has(stateOf(m.patches[1]), L"added from disk"));
    addLocal(m, {L"D:\\windows11.0-kb12-x64_1.msu", L"D:\\windows11.0-kb00012-x64_1.msu"});
    CHECK(tickedIn(m).starts_with(L"KB12 KB5143579(file) "));                  // KB12 is no number this can read in a name
    m = source();
    addFound(m, {entry(L"KB5143579", 10251)});
    CHECK(tickedIn(m) == L"KB5143579 ");
    addLocal(m, {L"D:\\windows11.0-kb5143579-x64_1.msu"});
    CHECK(tickedIn(m) == L"KB5143579(file) ");
    tick(m, 1, false);                                    // the file is not wanted after all
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 ");
    tick(m, 1, true); tick(m, 0, true);                   // both, by hand
    refresh(m);
    CHECK(tickedIn(m) == L"KB5143579 KB5143579(file) ");
}

static CatalogEntry named(const wchar_t* kb, const wchar_t* version) { auto e = entry(kb, 10300); e.title = std::wstring(L"2026-12 Cumulative Update for Windows 11, version ") + version + L" for x64-based Systems (" + kb + L")"; return e; }

TEST(patch_for_another_windows) {                         // refused before it is downloaded, not after
    auto m = source();
    addFound(m, {named(L"KB9", L"25H2"), named(L"KB2", L"26H1")});
    tick(m, 1, true);
    refresh(m);
    CHECK(tickedIn(m) == L"KB9 " && has(stateOf(m.patches[1]), L"another Windows version") && orderOf(m).downloads.empty());
    m.family = 28000;
    refresh(m);
    CHECK(tickedIn(m) == L"KB2 ");
    m.family = 0; m.familyProblem = L"x";                 // not known: nothing to compare with
    refresh(m);
    CHECK(tickedIn(m) == L"KB9 KB2 ");
}

TEST(another_folder) {                                    // what was ticked was meant for the first one
    auto m = source();
    addFound(m, {entry(L"KB12", 10400, "2027-01-14"), entry(L"KB6", 9974, "2026-11-12")});
    addLocal(m, {L"D:\\a.msu"});
    tick(m, 0, false); tick(m, 1, true);
    otherFolder(m);
    CHECK(m.folder.empty() && m.levels.empty() && m.rows.empty() && m.ticked.empty() && m.unopened && !m.oldStore && !viewOf(m).start);
    m.folder = L"E:\\RS"; m.unopened = false; m.empty = false; m.family = 26100;
    rowsRead(m, {row(L"26200.10300", L"Professional", L"0x9/1")});
    refresh(m);
    CHECK(tickedIn(m) == L"KB12 " && m.patches.size() == 3);                   // the rules again, for this source
    Model before;                                         // ticked before any folder was opened: stays
    addLocal(before, {L"D:\\a.msu"});
    otherFolder(before);
    refresh(before);
    CHECK(before.patches[0].ticked);
}

TEST(files_not_known_are_named) {
    auto m = source();
    addFound(m, {entry(L"KB12", 10400, "2027-01-14"), entry(L"KB11", 10300)});
    addLocal(m, {L"D:\\a.msu"});
    CHECK(untickWaiting(m) == L"KB12, KB11" && tickedIn(m) == L"(file) ");
    refresh(m);
    CHECK(tickedIn(m) == L"(file) " && untickWaiting(m).empty());
    tick(m, 0, true);                                     // tried again
    refresh(m);
    CHECK(waitsForFiles(m.patches[0]));
}

TEST(download_total) {
    auto m = source();
    CHECK(downloadText(m).empty());
    addLocal(m, {L"D:\\a.msu"});
    CHECK(downloadText(m).empty());
    m = withMonth(source());                              // the size in the catalog is that of the patch and of what it needs
    CHECK(downloadText(m) == L"To download: 2 patches, up to 5.0 GB.");
    tick(m, 1, false);
    refresh(m);
    CHECK(downloadText(m) == L"To download: 1 patch, up to 5.0 GB.");
    addFound(m, {entry(L"KB12", 10400)});                 // counts before its files are known
    CHECK(downloadText(m) == L"To download: 2 patches, up to 9.9 GB.");
    m.free = 12ull << 30;
    CHECK(downloadText(m) == L"To download: 2 patches, up to 9.9 GB.");
    m.free = 3ull << 30;
    CHECK(downloadText(m) == L"To download: 2 patches, up to 9.9 GB. Only 3.0 GB are free on that disk.");
    m.patches[0].entry.size = 0;
    CHECK(downloadText(m) == L"To download: 2 patches, up to 5.0 GB plus 1 of unknown size. Only 3.0 GB are free on that disk.");
    tick(m, 1, false); refresh(m);
    for (auto& p : m.patches) p.entry.size = 0;
    CHECK(downloadText(m) == L"To download: 1 patch, size not known.");
}

TEST(view_damaged_beside_old) {                           // the old source may be the only good one
    auto m = source();
    m.oldStore = m.oldLists = true; m.familyProblem = L"x"; m.family = 0;
    for (auto mode : {Mode::AddOnly, Mode::StartOver, Mode::KeepBuilds}) {
        m.mode = mode; m.image = L"D:\\x.iso";
        auto v = viewOf(m);
        CHECK(!v.start && !v.startOver && !v.addOnly && !v.keep && !v.deleteOld && has(v.whyStartOver, L"may be the good one"));
        m.image.clear(); m.imageFamily = 0;
        CHECK(has(viewOf(m).whyMonth, L"not known which Windows") && viewOf(m).whyMonth.find(L"choose the ISO") == std::wstring::npos);   // there is nothing to choose it with
        for (auto& text : {v.why, v.whyStartOver}) CHECK(text.find(L"Delete") == text.npos && text.find(L"only start over") == text.npos);
    }
    m.oldStore = m.oldLists = false; m.mode = Mode::AddOnly;
    CHECK(viewOf(m).startOver && has(viewOf(m).why, L"start over"));
}

TEST(dism_command) {
    CHECK(dismCommand(L"\\\\srv\\RS") == L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"\\\\srv\\RS\\WinSxS\" /LimitAccess");
    CHECK(has(dismCommand(L"D:\\"), L"/Source:\"D:\\WinSxS\""));
}

TEST(dism_command_usb) {
    auto dir = freshDir(L"usb");                          // its folders D to Z stand for the drives, and echo for DISM
    auto run = [&](bool wim) {
        auto line = std::regex_replace(std::regex_replace(dismUsbCommand(wim), std::wregex(L"%d:"), dir + L"\\%d"), std::wregex(L"DISM"), L"echo DISM");
        _wsystem((line + L" > " + dir + L"\\out.txt").c_str());
        auto b = readFile(dir + L"\\out.txt");
        return std::string(b.begin(), b.end());
    };
    CHECK(run(true).starts_with("No WinSxS.wim was found") && run(false).starts_with("No WinSxS was found"));
    putFile(dir + L"\\D\\WinSxS.wim", "x"); putFile(dir + L"\\E\\WinSxS.wim", "x"); putFile(dir + L"\\E\\WinSxS\\Manifests\\a", "x");
    auto e = utf8(dir) + "\\E\\WinSxS", start = std::string("DISM /Online /Cleanup-Image /RestoreHealth /Source:");
    CHECK(run(true).starts_with(start + "wim:" + e + ".wim:1 /LimitAccess") && run(true).find("\\D\\") == std::string::npos && run(true).find("No ") == std::string::npos);
    CHECK(run(false).starts_with(start + e + " /LimitAccess"));
}

TEST(share_as_typed) {
    CHECK(shareFrom(L" \\\\srv\\it\\RS\\ ") == L"\\\\srv\\it\\RS" && shareFrom(L"\\\\srv\\it\\RS\\WinSxS") == L"\\\\srv\\it\\RS" && shareFrom(L"").empty());
    for (auto wrong : {L"D:\\RS", L"srv", L"\\\\srv", L"\\\\?\\D:\\RS"}) CHECK_THROWS(shareFrom(wrong));
}

TEST(unreadable_list_is_said_and_stops_start) {
    auto m = source();
    m.levels.clear(); m.ticked.clear();
    m.listProblem = L"Cannot open D:\\RS\\builds.csv";
    CHECK(has(describe(m), L"builds cannot be read") && describe(m).find(L"no builds listed") == std::wstring::npos);
    addLocal(m, {L"D:\\a.cab"});
    for (auto mode : {Mode::AddOnly, Mode::StartOver}) {
        m.mode = mode; m.image = L"D:\\x.iso";
        CHECK(!viewOf(m).start && has(viewOf(m).why, L"press Open"));
    }
}

TEST(short_titles) {
    auto title = [](const wchar_t* t) { PatchRow p; p.entry.title = t; return titleOf(p); };
    CHECK(title(L"2026-12 Cumulative Update for Windows 11, version 24H2 for x64-based Systems (KB5143579) (26100.10251)") == L"2026-12 Cumulative Update, 24H2");
    CHECK(title(L"2026-11 Cumulative Update Preview for Windows 11, version 26H2 for x64-based Systems (KB5132057) (26300.10075)") == L"2026-11 Cumulative Update Preview, 26H2");
    CHECK(title(L"2026-12 Cumulative Update for .NET Framework 3.5 and 4.8.1 for Windows 11, version 26H2 for x64 (KB5137299)") == L"2026-12 Cumulative Update for .NET, 26H2");
}

TEST(window_texts) {
    CHECK(sizeText(43ull << 30) == L"43 GB" && sizeText(5339966907) == L"5.0 GB" && sizeText(12 << 20) == L"12 MB" && sizeText(1) == L"1 KB" && sizeText(0) == L"0 KB");
    auto m = source();
    { Model none; none.folder = L"D:\\New"; CHECK(has(describe(none), L"under What to do")); }
    CHECK(describe(m) == L"Windows 24H2/25H2/26H2 - size not measured - newest build 10248");
    m.measuring = true;
    CHECK(describe(m) == L"Windows 24H2/25H2/26H2 - measuring... - newest build 10248");
    m.measured = true; m.bytes = 94ull << 30;
    CHECK(describe(m) == L"Windows 24H2/25H2/26H2 - 94 GB - newest build 10248");
    m.family = 29500; m.levels.clear();
    CHECK(describe(m) == L"Windows family 29500 - 94 GB - no builds listed");
    m.empty = true;
    CHECK(has(describe(m), L"no repair source"));
    CHECK(forWindow(L"Another run is updating D:\\RS. Waiting for it to finish, then this one starts by itself (Ctrl+C to cancel).") ==
          L"Another run is updating D:\\RS. Waiting for it to finish, then this one starts by itself.");
    CHECK(forWindow(L"a\nb\r\nc") == L"a\r\nb\r\nc");
    CHECK(stepText(L"Extracting", 1ull << 30, 4ull << 30) == L"Extracting: 1.0 GB of 4.0 GB");
    CHECK(stepText(L"Copying", 1ull << 30, 4ull << 30) == L"Copying: 1.0 GB of 4.0 GB" && stepText(L"Comparing", 1 << 20, 4 << 20) == L"Comparing: 1 MB of 4 MB");
    CHECK(stepText(L"Measuring folders", 5, 20) == L"Measuring folders: 5 of 20");
    CHECK(stepText(L"D:\\Patches\\a.msu", 1 << 20, 4 << 20) == L"Checking a.msu: 1 MB of 4 MB");
    CHECK(stepText(L"a.msu", 1 << 20, 4 << 20) == L"Downloading a.msu: 1 MB of 4 MB");
    CHECK(stepText(L"a.msu", 0, 0) == L"Downloading a.msu");
    CHECK(stepText(L"windows11.0-kb5043080-x64_953449672073f8fb99badb4cc6d5d7849b9c83e8.msu", 0, 0) == L"Downloading windows11.0-kb5043080-x64.msu");
}

TEST(settings_any_character) {
    auto dir = freshDir(L"settings");
    wchar_t old[MAX_PATH]{};
    GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH);
    SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
    CHECK(settingsDir() == dir + L"\\WinSxSForge" && loadSetting(L"Folder").empty());
    for (auto name : {L"D:\\Reparatur \u00e4\u00f6\u00fc \u4fee\u5fa9 \U0001F600", L"D:\\a=b;c #[x]'s", L"\\\\srv\\share\\\u0416"}) {
        CHECK(saveSetting(L"Folder", name) && loadSetting(L"Folder") == name);
    }
    CHECK(saveSetting(L"Downloads", L"E:\\x") && loadSetting(L"Folder") == L"\\\\srv\\share\\\u0416" && loadSetting(L"Downloads") == L"E:\\x");
    CHECK(saveSetting(L"Downloads", L"") && loadSetting(L"Downloads").empty());
    SetEnvironmentVariableW(L"LOCALAPPDATA", old);
}
