// The rules of the image workflow, without a window
#include "flow.h"
#include "model.h"
#include "test.h"
#include "wimbuild.h"
#include <algorithm>
#include <ranges>

using namespace forge;

namespace {

const SYSTEMTIME kNow{2026, 12, 3, 23, 14, 5, 0, 0};
Edition edition(const wchar_t* id, const wchar_t* name, uint32_t build = 26300, uint32_t ubr = 10248, int index = 1) { return {index, id, name, L"x64", L"en-US", build, ubr}; }
const Edition kPro = edition(L"Professional", L"Windows 11 Pro");
ImageRow ready(const wchar_t* path, const wchar_t* dir, std::vector<Edition> editions, bool open = false) {
    ImageRow r{path, dir, ReadState::Ready};
    r.file = {path, L"install.wim", true, 8452ull << 20, 0, std::move(editions)};
    r.open = open;
    return r;
}
Home sample() {
    Home h;
    h.images = {ready(L"D:\\Images\\old10.iso", L"", {edition(L"Core", L"Windows 10 Home", 19045, 2965)}),
        ready(L"D:\\ISO\\maker.iso", L"D:\\ISO", {edition(L"Core", L"Windows 11 Home", 26200, 9445)}), ready(L"D:\\ISO\\Windows\\w25.iso", L"D:\\ISO", {edition(L"Professional", L"Windows 11 Pro", 26200, 10248)}),
        ready(L"D:\\Images\\w26.iso", L"", {edition(L"Enterprise", L"Windows 11 Enterprise"), edition(L"Professional", L"Windows 11 Pro", 26300, 10248, 2)}, true)};
    return h;
}
std::wstring shown(const std::vector<HomeRow>& rows) {
    std::wstring s;
    for (auto& r : rows) s += std::wstring(r.level, L' ') + r.before + r.text + (r.after.empty() ? L"" : L" (" + r.after + L")") + L"\n";
    return s;
}
bool is(const std::wstring& got, const std::wstring& wanted) { if (got == wanted) return true; printf("  got: %s\n", utf8(got).c_str()); return false; }
const HomeRow* row(const std::vector<HomeRow>& rows, const wchar_t* text) { auto r = std::ranges::find(rows, std::wstring(text), &HomeRow::text); return r == rows.end() ? nullptr : &*r; }

UpdateRow update(const wchar_t* kb, const wchar_t* package, const wchar_t* version, int order = 1, uint32_t ubr = 0) {
    UpdateRow r;
    r.info.file = std::wstring(L"D:\\P\\") + kb + L".msu"; r.info.kb = kb; r.info.package = package; r.info.version = version; r.info.title = L"Update"; r.info.ubr = ubr; r.info.size = 5018ull << 20;
    r.order = order;
    return r;
}
ImageDetails details() {
    ImageDetails d;
    d.readable = true;
    d.updates = {{L"Package_for_RollupFix", L"KB5135566", L"Security Update", L"26100.10248.1.23", PackageState::Installed}, {L"Package_for_RollupFix", L"KB5043080", L"", L"26100.1742.1.10", PackageState::Superseded}};
    d.languages = {{L"en", L"", L"English (en-US)", L"26100.1742.1.1", PackageState::Staged}};
    d.features = {{L"Hyper-V", L"Disabled"}};
    return d;
}
struct Folder {                                           // a settings folder for one test
    wchar_t old[MAX_PATH]{};
    explicit Folder(const wchar_t* name) { GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH); SetEnvironmentVariableW(L"LOCALAPPDATA", freshDir(name).c_str()); }
    ~Folder() { SetEnvironmentVariableW(L"LOCALAPPDATA", old); }
};

}

TEST(flow_wim_names) {
    Naming n;
    CHECK(is(wimName(n, kPro, kNow), L"WinSxS_Win11-26H2_Pro_12-26.wim"));
    auto late = edition(L"Professional", L"", 22621, 2861);
    late.version = L"23H2";
    CHECK(is(wimName(n, late, kNow), L"WinSxS_Win11-23H2_Pro_12-26.wim"));
    late.version = L"22H2";                               // a version of both
    CHECK(is(wimName(n, late, kNow), L"WinSxS_Win11-22H2_Pro_12-26.wim") && is(wimName(n, edition(L"Professional", L"", 19045, 2965), kNow), L"WinSxS_Win10-22H2_Pro_12-26.wim"));
    n.date = DatePart::MonthDayYear;
    CHECK(is(wimName(n, edition(L"Professional", L"", 19041, 508), kNow), L"WinSxS_Win10-2004_Pro_12-23-26.wim"));
    n = {L" Repair ", VersionPart::None, false, DatePart::None};
    CHECK(is(wimName(n, kPro, kNow), L"Repair.wim"));
    n = {L"", VersionPart::Display, false, DatePart::None};
    CHECK(is(wimName(n, kPro, kNow), L"Win11-26H2.wim"));
    n = {L"", VersionPart::None, false, DatePart::None};
    CHECK(!nameProblem(wimName(n, kPro, kNow)).empty());
    n = {L"R", VersionPart::Display, false, DatePart::None};
    CHECK(is(wimName(n, edition(L"Professional", L"", 26999), kNow), L"R_Win11.wim"));       // a version that has no name yet
}
TEST(flow_names_windows_cannot_have) {
    for (auto bad : {L"a/b.wim", L"a:b.wim", L"a?.wim", L"CON.wim", L"con", L"Lpt1.x.wim", L".wim", L" .wim", L"a.", L"a ", L"a\tb.wim", L"", L"..", L"aux .wim"}) CHECK(!nameProblem(bad).empty());
    for (auto good : {L"WinSxS_26H2_Pro_12-26.wim", L"a b.wim", L"\u00e4\u0416.wim", L"CONSOLE.wim", L"com.wim", L"a.b.wim"}) CHECK(is(nameProblem(good), L""));
    CHECK(!nameProblem(std::wstring(252, L'a') + L".wim").empty());
}
TEST(flow_folders) {
    for (auto bad : {L"", L"RepairWim", L"\\x", L"D:x", L"\\\\server", L"\\\\server\\", L"D:\\a?b", L"D:\\CON\\x", L"D:\\a.\\b"}) CHECK(!folderProblem(bad).empty());
    for (auto good : {L"D:\\", L"D:\\a\\b", L"\\\\server\\share", L"\\\\server\\share\\a"}) CHECK(is(folderProblem(good), L""));
    CHECK(cleanFolder(L"  \"D:\\a b\\\" ") == L"D:\\a b" && cleanFolder(L"D:\\") == L"D:\\" && cleanFolder(L"D:") == L"D:\\" && cleanFolder(L" ").empty());
}
TEST(flow_choices_are_remembered) {
    Folder f(L"flow_choices");
    auto c = loadChoices();
    CHECK(c.work.ends_with(L":\\WinSxSForge\\Work") && c.downloads.ends_with(L":\\Temp\\WinSxSForge\\Downloads") && c.saveIn.ends_with(L":\\WinSxSForge\\WIM"));
    CHECK(c.keepDays == 30 && c.downloadDays == 0 && c.months == 6 && c.naming == Naming{} && settingsProblem(c).empty());
    c.work = L"D:\\W"; c.keepDays = 0; c.downloadDays = 90; c.months = 12; c.proxy = L"proxy:8080"; c.naming = {L"", VersionPart::None, false, DatePart::None}; c.target = Target::Usb; c.share = L"\\\\s\\x"; c.folder = L"E:\\b";
    CHECK(saveChoices(c));
    auto d = loadChoices();
    CHECK(d.work == c.work && d.keepDays == 0 && d.downloadDays == 90 && d.months == 12 && d.proxy == c.proxy && d.naming == c.naming && d.target == Target::Usb && d.share == c.share && d.folder == c.folder);
    const auto own = defaultChoices();                    // whatever is saved
    CHECK(own.keepDays == 30 && own.downloadDays == 0 && own.months == 6 && own.proxy.empty() && own.work.ends_with(L":\\WinSxSForge\\Work") && own.downloads.ends_with(L":\\Temp\\WinSxSForge\\Downloads") && own.saveIn.ends_with(L":\\WinSxSForge\\WIM"));
    for (auto bad : {L"0", L"7", L"x"}) CHECK(saveSetting(L"DownloadMonths", bad) && loadChoices().months == 6);
    c.work = L"x"; CHECK(!settingsProblem(c).empty());
    c.work = c.downloads; CHECK(!settingsProblem(c).empty());
    c.work = L"D:\\W"; c.proxy = L"http://me:secret@proxy:80"; CHECK(!settingsProblem(c).empty());
    c.proxy = L"pro xy"; CHECK(!settingsProblem(c).empty());
    CHECK(saveSetting(L"NameParts", L"name,build,edition") && loadChoices().naming.version == VersionPart::Display);   // up to 0.05 the build could be in the name
}
TEST(flow_home_tree) {
    auto h = sample();
    CHECK(is(shown(homeRows(h, kNow)),
        L"Windows 11 x64\n 26H2\n  Images (D:\\Images)\n   w26.iso\n    install.wim\n     1. Windows 11 Enterprise\n     2. Windows 11 Pro\n"
        L" 25H2\n  D:\\ISO\n   maker.iso\n   Windows\\w25.iso\nWindows 10 x64\n 22H2\n  Images (D:\\Images)\n   old10.iso\n"));
    auto rows = homeRows(h, kNow);
    auto* file = row(rows, L"w26.iso");
    CHECK(file && file->build == L"26300.10248" && file->size == L"8,452" && file->open && file->image == 3);
    CHECK(row(rows, L"install.wim")->status == L"read-only");
    h.closed = {L"d:\\iso"};                              // without case
    CHECK(shown(homeRows(h, kNow)).find(L"maker.iso") == std::wstring::npos);
    h.closed.clear();
    h.filter = L"25h2";
    CHECK(is(shown(homeRows(h, kNow)), L"Windows 11 x64\n 25H2\n  D:\\ISO\n   maker.iso\n   Windows\\w25.iso\n"));
    h.filter = L"enterprise";                             // of an edition
    CHECK(shown(homeRows(h, kNow)).find(L"w26.iso") != std::wstring::npos && shown(homeRows(h, kNow)).find(L"w25") == std::wstring::npos);
}
TEST(flow_home_keys_are_unique) {
    auto h = sample();
    h.images.push_back(ready(L"D:\\ISO\\w26b.iso", L"D:\\ISO", {kPro}, true));                // the same folder below two versions
    std::set<std::wstring> keys;
    auto rows = homeRows(h, kNow);
    for (auto& r : rows) CHECK(keys.insert(r.key).second);
    h.loaded = row(rows, L"2. Windows 11 Pro")->key;
    CHECK(row(homeRows(h, kNow), L"2. Windows 11 Pro")->status == L"Loaded");
}
TEST(flow_images_that_cannot_be_read) {
    Home h;
    h.images = {{L"D:\\a\\x.iso", L""}, {L"D:\\a\\gone.iso", L"", ReadState::Gone}, {L"D:\\a\\bad.wim", L"D:\\a", ReadState::Failed, L"In use by another program"}, {L"D:\\a\\bad2.wim", L"", ReadState::Failed}};
    auto rows = homeRows(h, kNow);
    CHECK(row(rows, L"x.iso")->status == L"Reading..." && row(rows, L"gone.iso")->status == L"Not found" && row(rows, L"bad.wim")->status == L"In use by another program" && row(rows, L"bad2.wim")->status == L"Cannot be read");
    CHECK(is(shown(rows), L"Not read yet\n a (D:\\a)\n  x.iso\nCannot be used\n D:\\a\n  bad.wim\n a (D:\\a)\n  bad2.wim\n  gone.iso\n"));
    auto a = actionsOf(h, row(rows, L"gone.iso"));
    CHECK(a.forget && !a.rename && !a.remove && !a.load && a.where);
}
TEST(flow_what_can_be_done) {
    auto h = sample();
    auto rows = homeRows(h, kNow);
    auto a = actionsOf(h, nullptr);
    CHECK(!a.load && !a.rename && !a.where && !a.forget && !a.remove);
    a = actionsOf(h, row(rows, L"2. Windows 11 Pro"));
    CHECK(a.load && a.where && a.forget && !a.rename && !a.remove);
    a = actionsOf(h, row(rows, L"w26.iso"));
    CHECK(!a.load && a.rename && a.where && a.forget && a.remove);
    a = actionsOf(h, row(rows, L"D:\\ISO"));
    CHECK(!a.load && !a.rename && a.where && a.forget && !a.remove && imagesOf(h, *row(rows, L"D:\\ISO")).size() == 2);
    a = actionsOf(h, row(rows, L"26H2"));
    CHECK(!a.load && !a.where && !a.forget);
    h.images[0].open = true;
    h.images[0].file.editions[0].build = 22000;           // refused
    rows = homeRows(h, kNow);
    auto* ten = row(rows, L"1. Windows 10 Home");
    a = actionsOf(h, ten);
    CHECK(!a.load && !a.whyNotLoad.empty() && ten->status == a.whyNotLoad);
    h.images[3].file.iso = false; h.images[3].file.inside = L"install.swm (3 parts)";
    a = actionsOf(h, row(homeRows(h, kNow), L"w26.iso"));
    CHECK(!a.rename && !a.remove && a.forget);            // the other parts would stay behind
}
TEST(flow_list_of_images) {
    Home h;
    CHECK(addImages(h, L"", {L"D:\\a\\x.iso", L"D:\\A\\X.ISO"}).size() == 1);
    CHECK(addImages(h, L"D:\\a", {L"d:\\a\\x.iso", L"D:\\a\\\u0416.wim"}).size() == 1 && h.images[0].dir == L"D:\\a" && h.images[0].open && !h.images[1].open);
    auto back = imagesFrom(imagesText(h.images));
    CHECK(back.size() == 2 && back[1].path == L"D:\\a\\\u0416.wim" && back[1].dir == L"D:\\a" && back[0].state == ReadState::Waiting && !back[0].fresh);
    h.images[0].fresh = false; h.images[0].state = ReadState::Gone; h.images[1].state = ReadState::Ready;                     // the file can be there again: it is read again, and is still one line
    CHECK(addImages(h, L"", {L"D:\\a\\x.iso", h.images[1].path}) == std::vector<std::wstring>{L"D:\\a\\x.iso"} && h.images.size() == 2 && !h.images[0].fresh);
    CHECK(imagesFrom("\xEF\xBB\xBF\tD:\\y.iso\r\nrubbish\r\n\t\r\n\tD:\\Y.iso\n").size() == 1);
}
TEST(flow_rename) {
    auto r = ready(L"D:\\a\\x.iso", L"", {kPro});
    CHECK(renamed(r.path, L"new") == L"D:\\a\\new.iso" && renamed(r.path, L" new.ISO ") == L"D:\\a\\new.ISO" && renamed(r.path, L"a.b") == L"D:\\a\\a.b.iso" && renamed(r.path, L"x.wim") == L"D:\\a\\x.wim.iso");
    CHECK(renameProblem(r, L"new").empty() && !renameProblem(r, L"a/b").empty() && !renameProblem(r, L"  ").empty());
}
TEST(flow_temporary_folders) {
    TempFolder t{L"D:\\W\\WinSxS_26H2_Pro", L"WinSxS_26H2_Pro", L"26300.10248", L"", 1, 0, true, true};
    SYSTEMTIME day = kNow;
    CHECK(is(tempStatus(t, 30, 35, day), L"35 days old, deleted before the next build") && is(tempStatus(t, 30, 0, day), L"WIM made, kept until 22 Jan"));
    CHECK(is(tempStatus(t, 0, 99, day), L"WIM made"));
    t.wimMade = false;
    CHECK(is(tempStatus(t, 60, 10, day), L"Staged, kept until 11 Feb"));
    t.staged = false;
    CHECK(is(tempStatus(t, 0, 0, day), L"Not complete"));
}
TEST(flow_adding_updates) {
    std::vector<UpdateRow> list;
    auto d = details();
    Peeked p;
    p.good = {update(L"KB5143899", L"Package_for_RollupFix", L"26100.10253.1.1", 10253), update(L"KB5143579", L"Package_for_RollupFix", L"26100.10251.1.1", 10251), update(L"KB5143579", L"package_for_rollupfix", L"26100.10251.1.1", 10251),
        update(L"KB5135566", L"Package_for_RollupFix", L"26100.10248.1.23", 10248)};
    auto none = update(L"KB1", L"Package_for_SafeOSDU", L"1.0", 1);
    none.info.needed = false;
    p.good.push_back(none);
    p.bad = {{L"D:\\P\\x.cab", L"This is no Windows update."}};
    auto s = addUpdates(list, p, &d, 26100);
    CHECK(s.added == 2 && list.size() == 2 && list[0].info.kb == L"KB5143579" && list[1].info.kb == L"KB5143899");         // in the order in which they are loaded
    CHECK(s.have.size() == 1 && s.bad.size() == 2);
    auto m = messagesOf(s);
    CHECK(m.size() == 2 && m[0].title == L"Already installed" && !m[0].warning && is(m[0].lines.at(0), L"KB5135566 - Update (26100.10248)") && m[1].lines.size() == 2);
    CHECK(messagesOf(addUpdates(list, {{update(L"KB5143899", L"Package_for_RollupFix", L"26100.10253.1.1")}, {}}, &d, 26100)).size() == 1 && list.size() == 2);      // a second time: said, not added
    list.clear();                                         // before the image was looked into
    CHECK(addUpdates(list, {{update(L"KB5135566", L"Package_for_RollupFix", L"26100.10248.1.23"), update(L"KB5143899", L"Package_for_RollupFix", L"26100.10253.1.1")}, {}}, nullptr, 26100).added == 2);
    CHECK(takeOutInstalled(list, d, 26100).size() == 1 && list.size() == 1 && list[0].info.kb == L"KB5143899");
}
TEST(flow_existing_packages) {
    auto d = details();
    auto rows = packRows(&d, {L"features"});
    CHECK(rows.size() == 6 && rows[0].name == L"Updates" && rows[0].open && rows[1].level == 1 && rows[1].version == L"26100.10248" && rows[1].status == L"Installed" && rows[1].name == L"KB5135566 - Security Update");
    CHECK(rows[2].name == L"KB5043080" && rows[2].status == L"Superseded" && rows[4].name == L"English (en-US)" && rows[5].name == L"Features" && !rows[5].open);
    CHECK(packRows(&d, {}).back().status == L"Disabled");
    CHECK(packRows(nullptr, {}).size() == 1);
    ImageDetails unread;
    CHECK(packRows(&unread, {}).size() == 1 && packRows(&unread, {})[0].name != packRows(nullptr, {})[0].name);
}
CatalogEntry entry(const wchar_t* title, const wchar_t* kb, uint32_t ubr, const char* date, std::vector<std::wstring> versions = {}, bool preview = false, bool net = false) { return CatalogEntry{"id", title, kb, date, 1, ubr, preview, net, std::move(versions)}; }
const std::vector<CatalogEntry> kCatalog{entry(L"2026-12 Preview Cumulative Update for Windows 11 version 26H2 for x64-based Systems (KB1) (26300.10300)", L"KB1", 10300, "2026-12-22", {L"26H2"}, true), entry(L"2026-12 Security", L"KB2", 10253, "2026-12-18"),
    entry(L"2026-12", L"KB3", 10251, "2026-12-09"), entry(L"2026-12", L"KB5135566", 10248, "2026-12-09"), entry(L"2026-11", L"KB5", 10075, "2026-11-20", {}, true),
    entry(L"2026-12 NET", L"KB6", 0, "2026-12-09", {L"26H2"}, false, true), entry(L"2026-11 NET", L"KB7", 0, "2026-11-09", {L"25H2", L"26H2"}, false, true)};
std::vector<std::wstring> old(const std::vector<FoundRow>& rows) { return supersededFiles(rows, supersededRows(rows, 1, Show::All, L"")); }
TEST(flow_found_in_the_catalog) {
    auto d = details();
    auto rows = foundRows(kCatalog, kPro, &d, {}, {{L"D:\\D\\windows11.0-kb2-x64.msu"}, {L"D:\\D\\Windows11.0-KB3-arm64.msu"}, {L"D:\\D\\windows11.0-kb7-x64 (1).msu"}, {L"D:\\D\\windows11.0-kb7-x64.msu", true}});
    CHECK(rows.size() == 7 && rows[0].ticked && rows[0].can() && rows[0].file == FileState::None && rows[0].coveredBy.empty() && rows[0].version == L"26300.10300" && is(rows[0].title, L"2026-12 Preview Cumulative Update"));
    CHECK(rows[1].ticked && rows[1].file == FileState::Unverified && is(rows[1].path, L"D:\\D\\windows11.0-kb2-x64.msu") && rows[1].coveredBy.empty());
    CHECK(rows[2].ticked && rows[2].can() && rows[2].coveredBy == L"KB2" && rows[2].file == FileState::None);          // the one on the disk is for ARM
    CHECK(rows[3].installed && !rows[3].can() && !rows[4].installed && rows[4].older && rows[4].ticked && rows[4].can());      // PCs on its build need it
    CHECK(rows[5].ticked && rows[6].ticked && rows[6].coveredBy.empty() && rows[6].file == FileState::Verified && is(rows[6].path, L"D:\\D\\windows11.0-kb7-x64.msu"));
    std::vector<UpdateRow> list{update(L"KB2", L"p", L"1")};
    rows = foundRows(kCatalog, kPro, &d, list, {});
    CHECK(rows[1].listed && !rows[1].can() && !rows[1].ticked && rows[2].ticked);
    CHECK(foundRows({entry(L"x", L"KB8", 10248, "2026-12-01")}, kPro, nullptr, {}, {})[0].installed);      // the build of the image itself
}
TEST(flow_updates_of_another_version) {                   // shown and named, but not ticked: 0.01 ticked the .NET update of 26H2 for an image of 25H2
    const auto pro25 = edition(L"Professional", L"Windows 11 Pro", 26200, 8037);
    std::vector<CatalogEntry> all{entry(L"2026-12 Cumulative Update", L"KB5143899", 10253, "2026-12-11", {L"24H2", L"25H2", L"26H2"}), entry(L"NET 26H2", L"KB5137299", 0, "2026-12-08", {L"26H2"}, false, true),
        entry(L"2026-12 Cumulative Update for .NET Framework 3.5 and 4.8.1 for Windows 11, version 24H2 for x64 (KB5137282)", L"KB5137282", 0, "2026-12-08", {L"24H2", L"25H2"}, false, true)};
    auto rows = foundRows(all, pro25, nullptr, {}, {});
    CHECK(rows.size() == 3 && rows[0].ticked && rows[0].other.empty() && rows[2].ticked && rows[2].other.empty() && is(rows[2].title, L"2026-12 Cumulative Update for .NET"));
    CHECK(rows[1].can() && !rows[1].ticked && is(rows[1].other, L"for 26H2 PCs"));
    tickDefault(rows, 6);
    CHECK(!rows[1].ticked && rows[2].ticked);
    CHECK(foundRows({entry(L"2026-12 Preview", L"KB1", 10300, "2026-12-22", {L"26H2"}, true)}, pro25, nullptr, {}, {}).at(0).version == L"26300.10300");
    rows = foundRows(all, kPro, nullptr, {}, {});
    CHECK(rows.size() == 3 && rows[1].ticked && rows[1].other.empty() && !rows[2].ticked && is(rows[2].other, L"for 24H2 and 25H2 PCs"));
    auto d = details();                                   // the .NET update of the image says nothing about those for other versions
    d.updates.push_back({L"Package_for_DotNetRollup_481", L"KB5137290", L"", L"10.0.9366.1", PackageState::Installed});
    rows = foundRows(all, kPro, &d, {}, {});
    CHECK(rows[2].entry.kb == L"KB5137282" && !rows[2].older && !rows[1].older);
}
TEST(flow_newer_updates_of_another_version) {             // they replace nothing on the PCs of this one
    const auto pro24 = edition(L"Professional", L"Windows 11 Pro", 26100, 8037);
    auto net = [](const char* date, const wchar_t* kb, std::vector<std::wstring> versions) { return entry((wide(date).substr(0, 7) + L" Cumulative Update for .NET Framework 3.5 and 4.8.1 for Windows 11").c_str(), kb, 0, date, std::move(versions), false, true); };
    auto covered = [&](const std::vector<CatalogEntry>& all) { std::wstring s; for (auto& r : foundRows(all, pro24, nullptr, {}, {})) s += r.coveredBy + L"|"; return s; };
    CHECK(is(covered({net("2026-12-08", L"KB9", {L"26H2"}), net("2026-11-10", L"KB8", {L"24H2", L"25H2"}), net("2026-10-13", L"KB7", {L"24H2"}), net("2026-10-13", L"KB6", {L"26H2"})}), L"||KB8|KB9|"));
    // One for several versions is replaced when each of them has a newer one
    CHECK(is(covered({net("2026-12-08", L"KB9", {L"26H2"}), net("2026-11-10", L"KB8", {L"24H2", L"25H2"}), net("2026-10-13", L"KB7", {L"24H2", L"25H2", L"26H2"})}), L"||KB8|"));
    CHECK(is(covered({net("2026-12-08", L"KB9", {L"26H2"}), net("2026-10-13", L"KB7", {L"25H2", L"26H2"}), net("2026-10-13", L"KB5", {})}), L"|||"));
}
TEST(flow_same_version_of_another_update) {               // the .NET updates of 24H2 and 26H2 can have the same package and version, and not the same files
    auto a = update(L"KB5137282", L"Package_for_DotNetRollup_481", L"10.0.9366.1"), b = update(L"KB5137299", L"Package_for_DotNetRollup_481", L"10.0.9366.1");
    CHECK(!sameUpdate(a.info, b.info));
    std::vector<UpdateRow> list{a};
    CHECK(addUpdates(list, {{b}, {}}, nullptr, 26100).added == 1 && list.size() == 2);
    b.info.kb.clear();                                    // not known
    CHECK(sameUpdate(a.info, b.info));
}
TEST(flow_updates_of_23h2) {                              // its images say 22621, and no title has a build number
    auto e = edition(L"Professional", L"Windows 11 Pro", 22621, 2861);
    const std::vector<CatalogEntry> all{entry(L"2024-02 Cumulative Update for Windows 11 Version 23H2 for x64-based Systems (KB30)", L"KB30", 0, "2024-02-13", {L"22H2", L"23H2"}), entry(L"2024-01 Cumulative Update for Windows 11 Version 23H2 for x64-based Systems (KB20)", L"KB20", 0, "2024-01-09", {L"23H2"}),
        entry(L"2023-12 Cumulative Update for Windows 11 Version 23H2 for x64-based Systems (KB10)", L"KB10", 0, "2023-12-12", {L"23H2"}), entry(L"2023-11 Cumulative Update for Windows 11 Version 23H2 for x64-based Systems (KB9)", L"KB9", 0, "2023-11-14", {L"23H2"})};
    auto first = foundRows(all, e, nullptr, {}, {});
    CHECK(first.size() == 4 && first[0].other.empty() && is(first[1].other, L"for 23H2 PCs") && first[0].ticked && !first[1].ticked);
    e.version = L"23H2";
    ImageDetails d;
    d.readable = true;
    d.updates = {{L"Package_for_RollupFix", L"KB10", L"", L"22621.2861.1.1", PackageState::Installed}};
    auto rows = foundRows(all, e, &d, {}, {});
    CHECK(rows.size() == 4 && rows[2].installed && rows[3].older && !rows[1].older && !rows[0].older);
    CHECK(rows[0].coveredBy.empty() && rows[1].coveredBy == L"KB30" && rows[3].coveredBy == L"KB30" && is(rows[0].title, L"2024-02 Cumulative Update"));
    CHECK(!foundRows(all, e, nullptr, {}, {})[3].older);   // not known without the details
}
TEST(flow_months_of_the_version_of_the_image) {           // 23H2 still gets updates when those of 22H2 have ended
    auto e = edition(L"Professional", L"Windows 11 Pro", 22621, 1);
    e.version = L"22H2";
    const std::vector<CatalogEntry> all{entry(L"2026-11 A", L"KB11", 0, "2026-11-10", {L"23H2"}), entry(L"2025-10 B", L"KB10", 0, "2025-10-14", {L"22H2", L"23H2"}), entry(L"2025-09 C", L"KB9", 0, "2025-09-09", {L"22H2", L"23H2"}), entry(L"2025-07 D", L"KB7", 0, "2025-07-08", {L"22H2", L"23H2"})};
    using V = std::vector<size_t>;
    auto rows = foundRows(all, e, nullptr, {}, {}, 3);
    CHECK(rows.size() == 4 && !rows[0].ticked && rows[1].ticked && rows[2].ticked && !rows[3].ticked);
    CHECK((shownRows(rows, 3, Show::NotInstalled, L"") == V{0, 1, 2}) && (supersededRows(rows, 3, Show::All, L"") == V{3}));
    rows = foundRows({all[0]}, e, nullptr, {}, {}, 3);    // none for the image: the newest that there is
    CHECK((shownRows(rows, 3, Show::All, L"") == V{0}) && !rows[0].ticked);
    rows = foundRows({all[0], entry(L"2026-07 for others", L"KB8", 0, "2026-07-14", {L"23H2"}), entry(L"no date", L"KB5", 0, "", {L"22H2"})}, e, nullptr, {}, {}, 3);
    CHECK((shownRows(rows, 3, Show::All, L"") == V{0, 2}));
}
TEST(flow_updates_of_windows_10) {                        // it comes with .NET 4.8, and has three kinds of updates for it
    const auto ten = edition(L"Professional", L"Windows 10 Pro", 19041, 508);
    auto net = [](const wchar_t* month, const wchar_t* what, const wchar_t* kb, const char* date) { return entry((std::wstring(month) + L" Cumulative Update for .NET Framework " + what + L" for Windows 10 Version 22H2 for x64 (" + kb + L")").c_str(), kb, 0, date, {L"22H2"}, false, true); };
    const std::vector<CatalogEntry> all{entry(L"2026-12 Cumulative Update for Windows 10 Version 22H2 for x64-based Systems (KB5143583)", L"KB5143583", 0, "2026-12-08", {L"22H2"}), net(L"2026-12", L"3.5, 4.8 and 4.8.1", L"KB3", "2026-12-08"),
        net(L"2026-12", L"3.5 and 4.8", L"KB2", "2026-12-08"), net(L"2026-12", L"3.5 and 4.8.1", L"KB1", "2026-12-08"), net(L"2026-11", L"3.5 and 4.8", L"KB0", "2026-11-10")};
    auto rows = foundRows(all, ten, nullptr, {}, {});
    CHECK(rows.size() == 5 && rows[0].ticked && !rows[1].ticked && rows[2].ticked && !rows[3].ticked && rows[4].ticked && rows[1].can());
    CHECK(is(rows[0].title, L"2026-12 Cumulative Update") && is(rows[1].title, L"2026-12 Cumulative Update for .NET 3.5, 4.8 and 4.8.1") && is(rows[2].title, L"2026-12 Cumulative Update for .NET 3.5 and 4.8"));
    CHECK(rows[4].coveredBy == L"KB2" && rows[1].coveredBy.empty() && rows[3].coveredBy.empty());      // of its own kind
}
TEST(flow_updates_of_all_versions_of_windows_10) {        // they are one family: each update is for all of them, whatever its title names
    const std::vector<CatalogEntry> all{entry(L"2023-06 Cumulative Update for Windows 10 Version 21H2 for x64-based Systems (KB5027215)", L"KB5027215", 0, "2023-06-13", {L"21H2"}), entry(L"2021-06 Cumulative Update for Windows 10 Version 2004 for x64-based Systems (KB5004476)", L"KB5004476", 0, "2021-06-11", {L"2004"}),
        entry(L"2020-10 Cumulative Update Preview for .NET Framework 3.5 and 4.8 for Windows 10, version 20H2 for x64 (KB4580419)", L"KB4580419", 0, "2020-10-29", {L"20H2"}, true, true)};
    for (uint32_t build : {19041u, 19044u, 19045u}) {
        auto rows = foundRows(all, edition(L"Professional", L"Windows 10 Pro", build, 508), nullptr, {}, {});
        CHECK(rows.size() == 3);
        if (rows.size() == 3) CHECK(is(rows[0].title, L"2023-06 Cumulative Update") && is(rows[1].title, L"2021-06 Cumulative Update") && is(rows[2].title, L"2020-10 Cumulative Update Preview for .NET 3.5 and 4.8"));
    }
}
TEST(flow_filters_of_the_catalog) {
    std::vector<CatalogEntry> all{entry(L"2025-11 A", L"KB100", 500, "2025-11-11"), entry(L"2025-09 B", L"KB200", 400, "2025-09-09"), entry(L"2025-08 C", L"KB300", 300, "2025-08-31"), entry(L"2024-11 D", L"KB400", 200, "2024-11-12"), entry(L"no date", L"KB500", 600, "")};
    auto rows = foundRows(all, edition(L"Core", L"Windows 11 Home", 26100, 300), nullptr, {}, {{L"D:\\kb300-x64.msu"}, {L"D:\\kb200-x64.msu"}});
    using V = std::vector<size_t>;
    CHECK((shownRows(rows, 3, Show::All, L"") == V{0, 1, 4}));                 // three months from the newest that there is, whatever day it is today
    CHECK((shownRows(rows, 4, Show::All, L"") == V{0, 1, 2, 4}) && (shownRows(rows, 12, Show::All, L"") == V{0, 1, 2, 4}) && (shownRows(rows, 13, Show::All, L"").size() == 5) && shownRows(rows, 0, Show::All, L"").size() == 5);
    CHECK((shownRows(rows, 0, Show::NotInstalled, L"") == V{0, 1, 3, 4}) && (shownRows(rows, 0, Show::Downloaded, L"") == V{1, 2}));
    CHECK((shownRows(rows, 3, Show::NotInstalled, L" kb4 ") == V{3}) && (shownRows(rows, 3, Show::Downloaded, L"2024-11 d") == V{3}) && shownRows(rows, 0, Show::All, L"KB9").empty());
    CHECK(shownRows({}, 6, Show::All, L"").empty());
    CHECK(rows[0].ticked && rows[1].ticked && !rows[2].ticked && !rows[3].ticked && rows[4].ticked);   // the default: what the filters show at first
    auto ticked = [&] { V all; for (size_t i = 0; i < rows.size(); i++) if (rows[i].ticked) all.push_back(i); return all; };
    tickDefault(rows, 3);                                 // the months that the user has chosen
    CHECK((ticked() == V{0, 1, 4}));
    tickDefault(rows, 14);
    CHECK((ticked() == V{0, 1, 3, 4}));
    rows = foundRows(all, edition(L"Core", L"Windows 11 Home", 26100, 301), nullptr, {}, {}, 2);
    CHECK((ticked() == V{0, 4}));
}
TEST(flow_found_by_its_build) {
    const std::vector<CatalogEntry> all{entry(L"2026-11 A", L"KB100", 9711, "2026-11-11"), entry(L"2025-09 B", L"KB200", 8037, "2025-09-09"), entry(L"NET", L"KB300", 0, "2026-11-11", {}, false, true)};
    using V = std::vector<size_t>;
    for (uint32_t build : {26100u, 26200u, 26300u}) {     // one update for all of them: the number after the dot is the same
        auto rows = foundRows(all, edition(L"Core", L"Windows 11 Home", build, 9000), nullptr, {}, {});
        for (auto text : {L"26100.9711", L"26200.9711", L" 10.0.26100.9711 ", L"9711", L"26100.97", L".9711"}) CHECK((shownRows(rows, 3, Show::NotInstalled, text) == V{0}));
        CHECK((shownRows(rows, 3, Show::NotInstalled, L"26100.8037") == V{1}));                    // whatever the filters say
        for (auto text : {L"22631.9711", L"26100.9712", L"28000.9711"}) CHECK(shownRows(rows, 0, Show::All, text).empty());
    }
}
TEST(flow_what_is_checked) {
    auto rows = foundRows({entry(L"new", L"KB2", 10260, "2026-12-08"), entry(L"net", L"KB3", 0, "2026-12-08", {}, false, true)}, kPro, nullptr, {}, {{L"D:\\kb3-x64.msu", true}});
    rows[0].entry.size = 5ull << 30;
    CHECK(is(checkedText(rows, {0, 1}), L"Checked: 2. To download: 1 (5.0 GB). Ready to add: 1."));
    CHECK(is(checkedText(rows, {1}), L"Checked: 2 (1 not shown). To download: 1 (5.0 GB). Ready to add: 1."));       // by the filters
    rows[0].entry.size = 0;                               // the catalog does not always say it
    CHECK(is(checkedText(rows, {0, 1}), L"Checked: 2. To download: 1. Ready to add: 1."));
    rows[0].entry.size = 5ull << 30;
    rows[0].file = FileState::Unverified;
    CHECK(is(checkedText(rows, {0, 1}), L"Checked: 2. To verify: 1. Ready to add: 1."));
    rows[0].file = FileState::Damaged, rows[1].ticked = false;
    CHECK(is(checkedText(rows, {0, 1}), L"Checked: 1. To download: 1 (5.0 GB)."));
    rows[0].ticked = false;
    CHECK(is(checkedText(rows, {0, 1}), L"Nothing is checked."));
}
TEST(flow_months_without_updates) {
    CHECK(is(emptyText({{L"26H1", "2026-12"}}, 28000), L"The catalog gave nothing for 2026-12. Refresh asks again."));
    CHECK(is(emptyText({{L"20H2", ""}, {L"22H2", "2026-11"}, {L"22H2", "2026-12"}, {L"22H2", "2023-12", true}}, 19041), L"The catalog gave nothing for 20H2, 2026-11 to 2026-12. Refresh asks again."));      // of Windows 10 a month is that of all versions
    CHECK(is(emptyText({{L"24H2", "2026-11"}, {L"24H2", "2026-12"}, {L"25H2", "2026-08", true}, {L"26H2", "2026-12"}}, 26100), L"The catalog gave nothing for 24H2 2026-11 to 2026-12, 26H2 2026-12. Refresh asks again."));               // What Microsoft took back does not come back
    CHECK(emptyText({{L"23H2", "2026-11"}, {L"25H2", "2026-08", true}}, 26100).empty());
    CHECK(is(goneText({{L"22H2", "2024-12", true}, {L"22H2", "2023-12", true}, {L"22H2", "2024-01", true}, {L"22H2", "2026-12"}, {L"26H1", "2023-10", true}}, 19041), L"Microsoft no longer offers the updates of 2023-12 to 2024-01, 2024-12."));
    CHECK(is(goneText({{L"23H2", "2023-10", true}, {L"22H2", "2024-12", true}}, 22621), L"Microsoft no longer offers the updates of 22H2 2024-12, 23H2 2023-10."));
    CHECK(goneText({{L"22H2", "2026-12"}}, 22621).empty());
}
TEST(flow_names_of_versions) {
    CHECK(is(versionsText({L"26H2"}, L"or"), L"26H2") && is(versionsText({L"24H2", L"25H2"}, L"and"), L"24H2 and 25H2") && is(versionsText({L"24H2", L"25H2", L"26H2"}, L"or"), L"24H2, 25H2 or 26H2"));
}
TEST(flow_date_of_the_pc_is_wrong) {
    CHECK(clockText("2026-12-26", kCatalog, 26100).empty() && clockText("2026-12-22", kCatalog, 26100).empty() && clockText("2026-12-26", {}, 26100).empty());
    CHECK(is(clockText("2019-01-01", kCatalog, 26100), L"The date of this PC, 2019-01-01, seems to be wrong: the catalog has updates from 2026-12-22."));
    CHECK(clockText("2019-01-01", {}, 26100).find(L"2024-06") != std::wstring::npos);                       // also if the catalog could not be read
}
TEST(flow_files_of_several_updates) {                     // KB10 is made of two files, which have the numbers of KB11 and KB12
    const std::vector<CatalogEntry> all{entry(L"2026-12 NET", L"KB20", 0, "2026-12-08", {}, false, true), entry(L"2026-11 NET", L"KB10", 0, "2026-11-10", {}, false, true), entry(L"2026-11 NET", L"KB11", 0, "2026-11-10", {}, false, true)};
    OnDisk one{L"D:\\P\\kb11-x64.msu", true, {{L"KB10", 2}, {L"KB11", 1}}}, two{L"D:\\P\\kb12-x64.msu", true, {{L"KB10", 2}}};
    auto rows = foundRows(all, kPro, nullptr, {}, {one, two});
    CHECK(rows[1].file == FileState::Verified && rows[1].path == one.path && rows[1].more == std::vector<std::wstring>{two.path} && rows[2].path == one.path && rows[2].more.empty());
    CHECK((old(rows) == std::vector<std::wstring>{one.path, two.path}));
    CHECK(foundRows(all, kPro, nullptr, {}, {one})[1].file == FileState::None && foundRows(all, kPro, nullptr, {}, {one, one})[1].file == FileState::None);     // one is gone
    two.verified = false;
    CHECK(foundRows(all, kPro, nullptr, {}, {one, two})[1].file == FileState::Unverified);
    rows[2].coveredBy.clear();                            // a file that another update still needs stays
    CHECK(old(rows) == std::vector<std::wstring>{two.path});
}
TEST(flow_files_of_an_update_that_was_changed) {         // KB10 was made of more files. Now it can be one with its own number
    const std::vector<CatalogEntry> all{entry(L"2026-11 NET", L"KB10", 0, "2026-11-10", {}, false, true)};
    const OnDisk left{L"D:\\P\\kb11-x64.msu", true, {{L"KB10", 3}}}, own{L"D:\\P\\kb10-x64.msu", true}, half{L"D:\\P\\kb10-x64-ndp48.msu", true, {{L"KB10", 2}}};
    auto r = foundRows(all, kPro, nullptr, {}, {left, own})[0];
    CHECK(r.file == FileState::Unverified && r.path == own.path && r.more.empty());      // the catalog has to say whether it is all
    CHECK(foundRows(all, kPro, nullptr, {}, {half})[0].file == FileState::None && foundRows(all, kPro, nullptr, {}, {left})[0].file == FileState::None);
    const OnDisk before{L"D:\\P\\kb10-x64_1.msu", true}, now{L"D:\\P\\kb10-x64_2.msu", true, {{L"KB10", 1}}};
    CHECK(foundRows(all, kPro, nullptr, {}, {before, now})[0].path == now.path);         // the one that is known to be of it
}
TEST(flow_files_on_the_lists) {
    const auto a = update(L"KB1", L"p", L"1"), b = update(L"KB2", L"p", L"2"), c = update(L"KB3", L"p", L"3");
    std::map<std::wstring, KnownList> lists{{L"now", {{c}, {}}}, {L"kept", {{b}, {}}}};
    CHECK((listedFiles({a}, lists, L"now") == std::vector<std::wstring>{a.info.file, b.info.file}));         // the old list of the folder that is loaded does not count
    auto check = a;
    const std::wstring name = L"windows11.0-kb5043080-x64_953449672073f8fb99badb4cc6d5d7849b9c83e8.msu";
    check.info.file = L"D:\\root\\" + name;
    CHECK((notListed({L"D:\\root\\family\\" + name, L"d:\\p\\kb2.MSU", L"D:\\other\\kb2.msu", L"D:\\new.msu"}, {check, b}) == std::vector<std::wstring>{L"D:\\other\\kb2.msu", L"D:\\new.msu"}));
    check.info.file = L"D:\\mine.msu", check.info.kb = kCheckpointKb;            // the user has added it under another name
    CHECK((notListed({L"D:\\root\\family\\" + name, L"D:\\new.msu"}, {check}) == std::vector<std::wstring>{L"D:\\new.msu"}));
}
TEST(flow_deleting_the_file_of_an_update) {
    const auto u = update(L"KB1", L"p", L"1").info;
    CHECK(whyNotDeleted(u, {}, {}).empty() && whyNotDeleted(u, {L"D:\\P\\KB2.msu"}, {L"D:\\image.iso"}).empty());
    CHECK(is(whyNotDeleted(u, {L"d:\\p\\kb1.MSU"}, {}), L"It is on the list of another image, too. Take it off there first."));
    CHECK(is(whyNotDeleted(u, {}, {L"d:\\p\\kb1.MSU"}), L"It is in a temporary WinSxS folder. If that folder has to be made again, the file is needed. Delete the folder on Home first."));
    auto check = u;
    check.kb = kCheckpointKb;
    CHECK(is(whyNotDeleted(check, {}, {}), L"Newer updates build on KB5043080."));
    check.kb.clear(), check.file = L"D:\\P\\windows11.0-kb5043080-x64_95.msu";
    CHECK(!whyNotDeleted(check, {}, {}).empty());
}
TEST(flow_recycle_bin) {
    const std::vector<std::wstring> one{L"D:\\P\\a.msu"}, two{L"D:\\P\\a.msu", L"D:\\P\\b.msu"};
    CHECK(is(binText(1, 0, {}, false, L""), L"1 file was moved to the Recycle Bin."));
    CHECK(is(binText(0, 0, {}, true, L""), L"Stopped. 0 files were moved to the Recycle Bin."));
    CHECK(is(binText(2, 1, one, false, L""), L"2 files were moved to the Recycle Bin. 1 file was deleted for good, because the Recycle Bin has no room for that much. 1 file did not go to the Recycle Bin and stays: a.msu"));
    CHECK(is(binText(0, 0, two, false, L"Cannot delete c.msu"), L"2 files did not go to the Recycle Bin and stay, the first is a.msu. Cannot delete c.msu"));
    CHECK(is(binText(0, 0, one, true, L""), L"Stopped. 1 file did not go to the Recycle Bin and stays: a.msu"));
    CHECK(is(binText(1, 0, {}, false, L"Cannot delete c.msu"), L"1 file was moved to the Recycle Bin. Cannot delete c.msu"));
}
TEST(flow_downloads_that_are_superseded) {
    std::vector<CatalogEntry> all{entry(L"preview", L"KB1", 900, "2026-12-22", {}, true), entry(L"new", L"KB2", 800, "2026-12-08"), entry(L"old", L"KB3", 700, "2026-11-10"), entry(L"on the list", L"KB4", 600, "2026-10-10"), entry(L"needed", L"KB5043080", 1742 - 1200, "2024-09-10")};
    all.back().ubr = 1742; for (auto& e : all) if (e.ubr != 1742) e.ubr += 9000;
    auto file = [](const wchar_t* kb) { return OnDisk{std::wstring(L"D:\\P\\") + kb + L"-x64.msu"}; };
    std::vector<UpdateRow> list{update(L"KB4", L"p", L"1")};
    auto rows = foundRows(all, edition(L"Core", L"Windows 11 Home", 26200, 9750), nullptr, list, {file(L"kb1"), file(L"kb2"), file(L"kb3"), file(L"kb4"), file(L"kb5043080")});
    CHECK(old(rows) == std::vector<std::wstring>{L"D:\\P\\kb3-x64.msu"});      // not the checkpoint, which newer ones build on
    CHECK(old(foundRows({all[0], all[4]}, kPro, nullptr, {}, {file(L"kb1"), file(L"kb5043080")})).empty());
}
TEST(flow_superseded_section) {                           // what a newer one replaces and is older than the months that are shown
    const std::vector<CatalogEntry> all{entry(L"2026-12 new", L"KB1", 9900, "2026-12-08"), entry(L"2026-07 in the months", L"KB2", 9800, "2026-07-14"), entry(L"2026-06 A", L"KB3", 9700, "2026-06-09"), entry(L"2026-05 B", L"KB4", 9600, "2026-05-12"), entry(L"2026-04 on the list", L"KB5", 9500, "2026-04-14"),
        entry(L"2024-09", L"KB5043080", 0, "2024-09-10"), entry(L"no date", L"KB6", 0, ""), entry(L"2026-03 NET", L"KB7", 0, "2026-03-10", {}, false, true), entry(L"2026-02 NET", L"KB8", 0, "2026-02-10", {}, false, true), entry(L"2026-04 NET for others", L"KB9", 0, "2026-04-14", {L"26H2"}, false, true)};
    auto file = [](const wchar_t* kb) { return OnDisk{std::wstring(L"D:\\P\\") + kb + L"-x64.msu", true}; };
    auto rows = foundRows(all, edition(L"Core", L"Windows 11 Home", 26100, 9600), nullptr, {update(L"KB5", L"p", L"1")}, {file(L"kb2"), file(L"kb3"), file(L"kb4"), file(L"kb5"), file(L"kb7"), file(L"kb8")});
    using V = std::vector<size_t>;
    CHECK((supersededRows(rows, 6, Show::All, L"") == V{2, 3, 8}));            // not the newest of its kind, one on the list, the checkpoint, or one of which nobody knows how old it is
    CHECK((supersededRows(rows, 12, Show::All, L"").empty()) && supersededRows(rows, 0, Show::All, L"").empty());
    CHECK((supersededRows(rows, 3, Show::All, L"") == V{1, 2, 3, 8}));
    CHECK((supersededRows(rows, 6, Show::NotInstalled, L"") == V{2, 8}) && (supersededRows(rows, 6, Show::Downloaded, L" kb4") == V{3}));      // by the same filters as the others, and a text looks through all
    CHECK((supersededFiles(rows, V{2, 8}) == std::vector<std::wstring>{L"D:\\P\\kb3-x64.msu", L"D:\\P\\kb8-x64.msu"}) && supersededFiles(rows, {}).empty());
    rows[1].more = {L"D:\\P\\kb3-x64.msu"};             // it is replaced too, but not in the section
    CHECK((supersededFiles(rows, V{2, 8}) == std::vector<std::wstring>{L"D:\\P\\kb8-x64.msu"}));
}
// As the catalog gives them: before 2025-07-22 no title has a build number
const std::vector<CatalogEntry> k24{entry(L"2026-12 Cumulative Update for Windows 11, version 24H2 for x64-based Systems (KB5143899) (26100.10253)", L"KB5143899", 10253, "2026-12-11", {L"24H2"}),
    entry(L"2025-08 Cumulative Update for Windows 11 Version 24H2 for x64-based Systems (KB5063878) (26100.4946)", L"KB5063878", 4946, "2025-08-12", {L"24H2"}),
    entry(L"2025-07 Cumulative Update Preview for Windows 11 Version 24H2 for x64-based Systems (KB5062660) (26100.4770)", L"KB5062660", 4770, "2025-07-22", {L"24H2"}, true),
    entry(L"2025-07 Cumulative Update for Windows 11 Version 24H2 for x64-based Systems (KB5062553)", L"KB5062553", 0, "2025-07-08", {L"24H2"}),
    entry(L"2024-09 Cumulative Update for Windows 11 Version 24H2 for x64-based Systems (KB5043080)", L"KB5043080", 0, "2024-09-10", {L"24H2"})};
TEST(flow_the_checkpoint_has_no_number) {
    const std::vector<OnDisk> files{{L"D:\\P\\windows11.0-kb5062553-x64_ab.msu"}, {L"D:\\P\\windows11.0-kb5043080-x64_95.msu"}};
    auto rows = foundRows(k24, edition(L"Core", L"Windows 11 Home", 26100, 9000), nullptr, {}, files);
    CHECK(old(rows) == std::vector<std::wstring>{L"D:\\P\\windows11.0-kb5062553-x64_ab.msu"});
    CHECK(rows[4].coveredBy.empty() && rows[4].version == L"26100.1742" && rows[4].older && rows[3].coveredBy == L"KB5143899");
    CHECK(foundRows(k24, edition(L"Core", L"Windows 11 Home", 26100, 1742), nullptr, {}, {})[4].installed);
}
TEST(flow_updates_without_a_number) {
    auto older = [](uint32_t ubr) { std::wstring s; for (auto& r : foundRows(k24, edition(L"Core", L"Windows 11 Home", 26100, ubr), nullptr, {}, {})) s += r.older ? L'o' : r.installed ? L'i' : L'-'; return s; };
    CHECK(is(older(9000), L"-oooo") && is(older(4770), L"--ioo") && is(older(4900), L"--ooo"));
    CHECK(is(older(4769), L"----o"));                     // the image can be older than KB5062553: nobody knows
    auto late = k24; late[3].date = "2026-12-20";
    CHECK(!foundRows(late, edition(L"Core", L"Windows 11 Home", 26100, 11000), nullptr, {}, {})[3].older);                // a new one without a number is not old
}
TEST(flow_newer_is_told_by_the_month_first) {             // not every title has a build number, and the date can be that of a later correction
    std::vector<CatalogEntry> all{entry(L"2026-12 Cumulative Update", L"KB3", 0, "2026-12-08"), entry(L"2026-11 Cumulative Update", L"KB2", 10075, "2026-11-10"), entry(L"2026-10 Cumulative Update", L"KB1", 0, "2026-12-15")};
    std::vector<OnDisk> files{{L"D:\\kb3-x64.msu"}, {L"D:\\kb2-x64.msu"}, {L"D:\\kb1-x64.msu"}};
    auto covered = [&] { std::wstring s; for (auto& r : foundRows(all, edition(L"Core", L"Windows 11 Home", 26100, 300), nullptr, {}, files)) s += r.coveredBy + L"|"; return s; };
    CHECK(is(covered(), L"|KB3|KB3|"));
    all[1].title = L"2026-12 Cumulative Update";          // the same month: by the number, or by the date if one has none
    all[1].date = "2026-12-01", all[2].title = L"2026-12 Cumulative Update", all[2].ubr = 10076, all[2].date = "2026-11-30";
    CHECK(is(covered(), L"|KB3|KB3|"));
    all = {entry(L"without a month", L"KB3", 10300, ""), entry(L"2026-11 Cumulative Update", L"KB2", 0, "2026-11-10"), entry(L"2026-10 Cumulative Update", L"KB1", 0, "")};
    CHECK(is(covered(), L"|||"));                         // nobody knows how old KB3 is, so nothing is said to be older
}
TEST(flow_files_of_other_pcs) {
    const auto net = entry(L"net", L"KB5137282", 0, "2026-12-08", {}, false, true);
    for (auto n : {L"D:\\windows10.0-kb5137282-x86.msu", L"D:\\windows10.0-kb5137282-x86-ndp48.msu", L"D:\\windows10.0-kb5137282-arm64.msu"}) CHECK(foundRows({net}, kPro, nullptr, {}, {{n}})[0].file == FileState::None);
    // With the name that the catalog gives it can only be from there
    CHECK(foundRows({net}, kPro, nullptr, {}, {{L"D:\\windows10.0-kb5137282-x64_ec424eeaad54167700c09cf52e3b9eda1311eb41.cab"}})[0].file == FileState::Unverified);
}
TEST(flow_cab_of_the_user) {                              // the catalog has .msu files, so its checksum says nothing about a .cab
    auto rows = foundRows({entry(L"net", L"KB5137282", 0, "2026-12-08", {}, false, true)}, kPro, nullptr, {}, {{L"D:\\P\\windows11.0-kb5137282-x64.cab"}});
    CHECK(rows[0].file == FileState::None && rows[0].path.empty());
    rows = foundRows({entry(L"net", L"KB5137282", 0, "2026-12-08", {}, false, true)}, kPro, nullptr, {}, {{L"D:\\P\\windows11.0-kb5137282-x64.cab", true}});
    CHECK(rows[0].file == FileState::Verified);           // it was the one of the catalog
}
TEST(flow_steps) {
    BuildOrder o;
    o.temp = L"D:\\W\\x"; o.edition = kPro; o.wim = L"D:\\R\\a.wim";
    o.updates = {update(L"KB2", L"p", L"1").info};
    TempFolder old{L"D:\\W\\WinSxS_25H2_Enterprise", L"WinSxS_25H2_Enterprise", L"", L"", 14310ull << 20, 0, true, true};
    FILETIME now; GetSystemTimeAsFileTime(&now);
    old.used = (((int64_t)now.dwHighDateTime << 32) | now.dwLowDateTime) - 35ll * 864000000000;
    o.old = {old};
    auto s = stepsOf(o, 0);
    CHECK(s.size() == 6 && is(s[0].text, L"Stage WinSxS of Windows 11 Pro (done with Load)") && is(s[1].text, L"Delete WinSxS_25H2_Enterprise (35 days old)") && is(s[1].right, L"14,310 MB"));
    CHECK(is(s[2].text, L"Add KB2 - Update") && s[2].right == L"5,018 MB" && s[3].kind == StepKind::Check && is(s[4].text, L"Build a.wim") && is(s[5].text, L"Check the WIM"));
    const auto two = update(L"KB2", L"p", L"1");
    auto twin = two.info, upper = two.info;
    twin.file = L"D:\\P\\kb2.cab", upper.file = L"d:\\p\\kb2.msu", upper.package.clear();
    CHECK(startsFresh({update(L"KB9", L"p", L"2").info}, {two}) && !startsFresh({upper}, {two}) && !startsFresh({twin}, {two}) && !startsFresh({}, {}));
    const auto net35 = update(L"", L"Microsoft-Windows-NetFx3-OnDemand-Package", L"10.0.26100.1");             // goes in before the monthly ones
    CHECK(startsFresh({two.info}, {two, net35}) && !startsFresh({}, {two, net35}) && !startsFresh({two.info, net35.info}, {two, net35}) && !startsFresh({net35.info}, {two, net35}));
    CHECK(overall(0, 4, 0) == L"0 %" && overall(3, 4, 1) == L"100 %" && percentOf(1, 4, 0.5) == 37 && percentOf(9, 4, 5) == 100);
}
TEST(flow_notes_and_space) {
    BuildOrder o;
    o.work = L"D:\\W"; o.temp = L"D:\\W\\x"; o.edition = kPro; o.wim = L"D:\\R\\a.wim";
    auto one = spaceFor(o, 10ull << 30);
    CHECK(one.size() == 1 && one[0].bytes > 4ull << 30 && one[0].bytes < 8ull << 30);
    o.updates = {update(L"KB2", L"p", L"1").info};
    CHECK(spaceFor(o, 10ull << 30)[0].bytes > one[0].bytes);
    auto n = notesOf(o, {{L"D:\\W", 45ull << 30}}, [](auto&) { return std::optional<uint64_t>(445ull << 30); });
    CHECK(n.size() == 3 && is(n[0], L"Needs about 45 GB free on D: while it works. 445 GB are free.") && n[1].find(L"left out") != n[1].npos && is(n[2], L"This WIM is for Pro, Enterprise and Education, which have the same files. Home and the N editions need one of their own."));
    o.edition = edition(L"Core", L"Windows 11 Home");
    CHECK(is(notesOf(o, {{L"D:\\W", 45ull << 30}}, [](auto&) { return std::optional<uint64_t>(); }).back(), L"This WIM is for Windows 11 Home. Other editions need one of their own."));
    n = notesOf(o, {{L"D:\\W", 45ull << 30}}, [](auto&) { return std::optional<uint64_t>(5ull << 30); });
    CHECK(n[0].find(L"Only 5.0 GB are free") != n[0].npos);
    // Unpacked in %TEMP% one after the other, so the biggest counts; and before the WIM is written
    const auto gb = 1ull << 30;
    o.updates = {update(L"KB2", L"p", L"1").info, update(L"KB3", L"p", L"2").info};
    o.updates[0].unpack = 3 * gb, o.updates[1].unpack = 2 * gb, o.unpack = L"C:\\T";
    auto apart = spaceFor(o, 10 * gb);
    CHECK(apart.size() == 2 && apart[1].dir == L"C:\\T" && apart[1].bytes == 3 * gb);
    o.wim = L"E:\\a.wim";
    CHECK(spaceFor(o, 10 * gb).size() == 3);
    o.wim = L"C:\\a.wim";
    CHECK(spaceFor(o, 10 * gb).size() == 2 && spaceFor(o, 10 * gb)[1].bytes == wimSpaceFor(10 * gb + 4 * o.updates[0].size));
    o.wim = L"E:\\a.wim", o.unpack = L"D:\\T";
    CHECK(spaceFor(o, 10 * gb).size() == 2 && spaceFor(o, 10 * gb)[0].bytes == 4 * o.updates[0].size + 3 * gb);
    // What is in the folder already needs no more room there, and is in its size
    o.in = {o.updates[0].file};
    CHECK(spaceFor(o, 10 * gb)[0].bytes == 2 * o.updates[1].size + 2 * gb && spaceFor(o, 10 * gb)[1].bytes == wimSpaceFor(10 * gb + 2 * o.updates[1].size));
    // One was taken off: the folder goes, and is made anew with the others
    o.fresh = o.temp, o.temp.clear();
    CHECK(spaceFor(o, 10 * gb)[0].bytes == 4 * o.updates[0].size + 3 * gb && spaceFor(o, 10 * gb)[1].bytes == wimSpaceFor(10 * gb + 2 * o.updates[1].size));
    o.fresh.clear();                                      // there is no folder
    CHECK(spaceFor(o, 10 * gb)[0].bytes == 10 * gb + 4 * o.updates[0].size + 3 * gb && spaceFor(o, 10 * gb)[1].bytes == wimSpaceFor(10 * gb + 4 * o.updates[0].size));
    o.updates.clear();
    CHECK(notesOf(o, {{L"D:\\W", 45ull << 30}}, [](auto&) { return std::optional<uint64_t>(); }).size() == 2);
}
TEST(flow_load_button) {
    CHECK(loadButton(false, false, false, true) == LoadButton::Load && loadButton(false, false, false, false) == LoadButton::Load);
    CHECK(loadButton(true, false, true, true) == LoadButton::Unload);         // what is loaded is selected
    CHECK(loadButton(true, false, false, false) == LoadButton::Unload);       // nothing is
    CHECK(loadButton(true, false, false, true) == LoadButton::Load);          // another image is
    CHECK(loadButton(true, true, true, true) == LoadButton::Cancel && loadButton(true, true, false, false) == LoadButton::Cancel && loadButton(true, true, false, true) == LoadButton::Cancel);        // what is being made can be stopped, whatever is selected
}
TEST(flow_questions_of_load) {
    StagePlan plan;
    plan.place = L"D:\\W\\11.26100.x64", plan.bytes = 13ull << 30;
    const auto old = edition(L"Professional", L"Windows 11 Pro", 26100, 4349), first = edition(L"Professional", L"Windows 11 Pro", 26100, 1);
    auto q = loadQuestion(plan, old, nullptr, L"");
    CHECK(q && !q->choose && !q->warn && is(q->main, L"Make the temporary WinSxS folder for Windows 11 Pro 24H2 (26100.4349)?") && q->more.find(L"13 GB") != q->more.npos);
    q = loadQuestion(plan, first, nullptr, L"");
    CHECK(q && q->warn && q->more.find(L"has no updates") != q->more.npos);
    plan.originals = {200, 100};
    q = loadQuestion(plan, old, nullptr, L"");
    CHECK(q && q->warn && q->more.find(L"100 of 200") != q->more.npos && q->more.find(L"ResetBase") != q->more.npos);
    // Another store is loaded: what becomes of its folder is asked
    q = loadQuestion(plan, old, &kPro, L"D:\\W\\11.26100.x64_26H2_Pro");
    CHECK(q && q->choose && q->warn && is(q->main, L"Windows 11 Pro 26H2 (26300.10248) is loaded. Keep its temporary WinSxS folder?") && q->more.find(L"24H2") != q->more.npos && q->more.find(L"ResetBase") != q->more.npos);
    plan.reuse = true;                                    // it is there already, so what the image lacks was said before
    CHECK(!loadQuestion(plan, first, nullptr, L"") && !loadQuestion(plan, old, &kPro, L"d:\\w\\11.26100.X64"));
    q = loadQuestion(plan, old, &kPro, L"D:\\W\\other");
    CHECK(q && q->choose && q->keep && !q->warn && q->more.find(L"ResetBase") == q->more.npos && q->more.find(L"brings it back") != q->more.npos);
    q = loadQuestion(plan, old, &kPro, L"D:\\W\\other", false);                  // an update went in only halfway
    CHECK(q && q->choose && !q->keep && q->more.find(L"brings it back") == q->more.npos && q->more.find(L"not complete") != q->more.npos);
}
TEST(flow_updates_in_a_folder_that_was_loaded_before) {
    const auto a = update(L"KB1", L"p", L"1"), b = update(L"KB2", L"p", L"2"), c = update(L"KB3", L"p", L"3");
    auto files = [](const std::vector<UpdateInfo>& in) { std::wstring s; for (auto& u : in) s += u.kb; return s; };
    auto kbs = [](const std::vector<UpdateRow>& list) { std::wstring s; for (auto& u : list) s += u.info.kb; return s; };
    std::vector<UpdateInfo> gone;
    std::vector<UpdateRow> list;
    CHECK(is(files(updatesInFolder(list, nullptr, {a, b}, gone, nullptr, 26100)), L"KB1KB2") && is(kbs(list), L"KB1KB2"));
    // KB2 was taken off, and stays off
    list = {a};
    KnownList before{list, {a.info, b.info}};
    CHECK(is(files(updatesInFolder(list, &before, {a, b}, gone, nullptr, 26100)), L"KB1KB2") && is(kbs(list), L"KB1"));
    // The file of KB3 was away at the first Load. Now it is there: nobody took it off
    auto in = updatesInFolder(list, &before, {a, b, c}, gone, nullptr, 26100);
    CHECK(is(files(in), L"KB1KB2KB3") && is(kbs(list), L"KB1KB3"));
    before = {{a}, {a.info}};
    list = before.list;
    in = updatesInFolder(list, &before, {a, c}, gone, nullptr, 26100);
    CHECK(is(kbs(list), L"KB1KB3") && !startsFresh(in, list));
    // The same update as another file is the same
    auto cab = a;
    cab.info.file = L"D:\\P\\kb1.cab";
    list = {cab}, before = {list, {a.info}};
    in = updatesInFolder(list, &before, {a}, gone, nullptr, 26100);
    CHECK(list.size() == 1 && in.size() == 1 && !startsFresh(in, list) && startsFresh(in, {}));
    list.clear();
    in = updatesInFolder(list, &before, {cab}, gone, nullptr, 26100);
    CHECK(list.empty() && startsFresh(in, list));
    // Files that are gone since: on the list, taken off, and one that was never on it
    UpdateInfo ga, gb, gc;
    ga.file = a.info.file, gb.file = b.info.file, gc.file = c.info.file, gc.kb = L"KB3";
    gone = {ga, gb, gc}, list = {a}, before = {list, {a.info, b.info}};
    in = updatesInFolder(list, &before, {}, gone, nullptr, 26100);
    CHECK(is(files(in), L"KB1KB2") && startsFresh(in, list) && gone.size() == 1 && gone[0].kb == L"KB3");
    // The image has it by itself
    const auto d = details();
    const auto has = update(L"KB5135566", L"Package_for_RollupFix", L"26100.10248.1.23", 1, 10248);
    gone.clear(), list.clear(), before = {{}, {has.info}};
    CHECK(updatesInFolder(list, &before, {has}, gone, &d, 26100).empty() && list.empty());
}
TEST(flow_checkpoint_is_missing) {
    const auto old = edition(L"Professional", L"Windows 11 Pro", 26100, 4349);
    auto monthly = update(L"KB5143899", L"Package_for_RollupFix", L"26100.10253.1.1", 1, 10253), net = update(L"KB5137282", L"Package_for_DotNetRollup_481", L"10.0.9.1"), check = update(L"KB5043080", L"Package_for_RollupFix", L"26100.1742.1.10", 0, 1742);
    CHECK(checkpointHint({monthly}, old, false).find(L"KB5043080") != std::wstring::npos);
    CHECK(checkpointHint({check, monthly}, old, false).empty() && checkpointHint({monthly}, old, true).empty() && checkpointHint({net}, old, false).empty() && checkpointHint({}, old, false).empty() && checkpointHint({check}, old, false).empty());
    CHECK(checkpointHint({monthly}, edition(L"Professional", L"Windows 11 Pro", 26100, 1742), false).empty());             // the image is that update
    CHECK(checkpointHint({monthly}, edition(L"Professional", L"Windows 11 Pro", 22621, 2861), false).empty());
}
TEST(flow_new_windows_in_the_catalog) {
    CHECK(newWindowsText({}).empty());
    CHECK(is(newWindowsText({L"Windows 11 27H2", L"Windows 12"}), L"The catalog also has updates for Windows 11 27H2, Windows 12. This version of the program does not know that Windows yet."));
}
TEST(flow_copy_rules) {
    CHECK(is(dismFor(L"\\\\server\\share\\a.wim"), L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"wim:\\\\server\\share\\a.wim:1\" /LimitAccess"));
    CHECK(targetProblem(Target::Share, L"\\\\server\\share\\x").empty() && !targetProblem(Target::Share, L"D:\\x").empty() && !targetProblem(Target::Share, L"").empty());
    CHECK(targetProblem(Target::Folder, L"D:\\x").empty() && !targetProblem(Target::Folder, L"x").empty() && !targetProblem(Target::Usb, L"").empty() && targetProblem(Target::Usb, L"F:\\").empty());
}
TEST(flow_folder_on_a_usb_drive) {
    for (auto same : {L"Repair\\Wims", L"\\Repair\\Wims\\", L" \"F:\\Repair\\Wims\" ", L"f:/Repair/Wims"}) CHECK(is(onDrive(same, L"F:\\"), L"Repair\\Wims"));
    for (auto top : {L"", L" ", L"\\", L"F:", L"F:\\"}) CHECK(is(onDrive(top, L"F:\\"), L""));
    CHECK(is(onDrive(L"E:\\x", L"F:\\"), L"E:\\x") && is(onDrive(L"Repair", L""), L"Repair"));
    auto problem = [](const wchar_t* typed) { return targetProblem(Target::Usb, joinPath(L"F:\\", onDrive(typed, L"F:\\"))); };
    for (auto good : {L"", L"Repair Sources\\26200\\Wims", L"F:\\x"}) CHECK(problem(good).empty());
    for (auto other : {L"E:\\x", L"E:", L"\\\\server\\share"}) CHECK(is(problem(other), L"This folder is not on the drive that is chosen above. Choose its drive there, and type only the folder, such as RepairWim."));
    for (auto bad : {L"a?b", L"..\\x", L"a\\\\b", L"CON", L"x."}) CHECK(!problem(bad).empty());
    CHECK(is(dismFor(joinPath(joinPath(L"F:\\", L"Repair Sources\\Wims"), L"a.wim")), L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"wim:F:\\Repair Sources\\Wims\\a.wim:1\" /LimitAccess"));
}
TEST(flow_folder_from_browse_for_usb) {
    const std::vector<Drive> drives{{L"E:\\", L"ONE"}, {L"F:\\", L"TWO"}};
    std::wstring root = L"E:\\", folder = L"old";
    CHECK(pickedUsb(L"E:\\a\\b", drives, root, folder).empty() && root == L"E:\\" && is(folder, L"a\\b"));
    CHECK(pickedUsb(L"f:\\c", drives, root, folder).empty() && root == L"F:\\" && is(folder, L"c"));                  // on the other one: that is chosen then
    CHECK(pickedUsb(L"E:\\", drives, root, folder).empty() && root == L"E:\\" && folder.empty());
    folder = L"keep";
    for (auto no : {L"C:\\x", L"\\\\server\\share\\x", L""}) CHECK(is(pickedUsb(no, drives, root, folder), L"This folder is not on a USB drive. Choose one that is, or choose Folder above instead of USB drive.") && root == L"E:\\" && folder == L"keep");
    CHECK(!pickedUsb(L"E:\\x", {}, root, folder).empty());
}
TEST(flow_family_of_a_wim) {
    auto made = [](const wchar_t* build) { return L"Image: x. Build: 19045.1.iso. Edition: Windows 11 Pro. Build: " + std::wstring(build) + L". Updates: KB1. Made by WinSxSForge 0.07."; };
    CHECK(familyIn(made(L"26300.10248")) == 26100 && familyIn(made(L"26100.1")) == 26100 && familyIn(made(L"22631.6200")) == 22621 && familyIn(made(L"28000.1")) == 28000 && familyIn(made(L"19045.5")) == 19041);
    CHECK(!familyIn(L"") && !familyIn(L"Build: 26100.1") && !familyIn(made(L"x")) && !familyIn(made(L"30000.1")) && !familyIn(made(L"22000.1")));
    CHECK(is(alwaysText(26100), L"Always do this for 24H2, 25H2 and 26H2") && is(alwaysText(22621), L"Always do this for 22H2 and 23H2") && is(alwaysText(28000), L"Always do this for 26H1"));
    CHECK(is(alwaysText(19041), L"Always do this for Windows 10 2004, 20H2, 21H1, 21H2 and 22H2") && is(alwaysText(0), L"Always do this for WIMs of this Windows"));
}
static Place at(const wchar_t* dir, bool list = false) { return {dir, list}; }
TEST(flow_places_that_are_saved) {
    Folder f(L"flow_places");
    auto c = loadChoices();
    CHECK(c.always.empty());
    c.target = Target::Folder, c.folder = L"D:\\last", c.share = L"\\\\s\\last";
    CHECK(!hasPlace(c, 26100) && placeFor(c, 26100) == at(L"D:\\last"));
    keepPlace(c, 26100, {L"D:\\Repair_Sources\\26200\\Wims", true}, true);
    keepPlace(c, 22621, {L"D:\\Repair_Sources\\22631\\Wims"}, true);
    CHECK(c.folder == L"D:\\last" && hasPlace(c, 26100) && placeFor(c, 26100) == at(L"D:\\Repair_Sources\\26200\\Wims", true) && placeFor(c, 22621) == at(L"D:\\Repair_Sources\\22631\\Wims"));
    CHECK(!hasPlace(c, 28000) && placeFor(c, 28000) == at(L"D:\\last") && !hasPlace(c, 0));
    keepPlace(c, 28000, {L"D:\\once", true}, false);     // counts for this copy, and is the one that the field shows the next time
    CHECK(!hasPlace(c, 28000) && placeFor(c, 28000) == at(L"D:\\once"));
    c.target = Target::Share;                             // each kind has its own
    CHECK(!hasPlace(c, 26100) && placeFor(c, 26100) == at(L"\\\\s\\last"));
    keepPlace(c, 26100, {L"\\\\srv\\a b\\Wims"}, true);
    CHECK(saveChoices(c) && loadChoices().always == c.always && c.always.size() == 3);
    CHECK(saveChoices(c) && loadChoices().always == c.always);
    c.target = Target::Folder;
    forgetPlace(c, 26100, placeFor(c, 26100));            // and the path stays in the field
    CHECK(!hasPlace(c, 26100) && placeFor(c, 26100) == at(L"D:\\Repair_Sources\\26200\\Wims") && c.always.size() == 2);
    CHECK(saveChoices(c) && loadChoices().always == c.always);
    keepPlace(c, 26100, placeFor(c, 26100), true);        // typed first, then checked: it is not offered for the WIMs of another Windows
    CHECK(placeFor(c, 26100) == at(L"D:\\Repair_Sources\\26200\\Wims") && c.folder.empty() && placeFor(c, 28000) == Place());
    forgetPlace(c, 26100, placeFor(c, 26100));
    keepPlace(c, 0, {L"D:\\x"}, true);                   // not known what it is for
    CHECK(c.always.size() == 2 && c.folder == L"D:\\x");
}
TEST(flow_place_on_a_usb_drive) {
    Folder f(L"flow_places_usb");
    auto c = loadChoices();
    c.target = Target::Usb, c.folder = L"D:\\last";
    CHECK(placeFor(c, 26100) == Place());
    keepPlace(c, 26100, {L"Repair\\Wims", true, 0xBEEF, L"MY DRIVE"}, true);
    keepPlace(c, 22621, {L"", false, 0xFFFFFFFF, L""}, true);                    // the top of a drive without a name
    keepPlace(c, 28000, {L"x"}, true);                    // a drive that cannot be told from others
    CHECK(c.always.size() == 2 && c.folder == L"D:\\last" && hasPlace(c, 26100) && hasPlace(c, 22621) && !hasPlace(c, 28000));
    CHECK(saveChoices(c) && loadChoices().always == c.always && is(loadSetting(L"CopyUsb26100Drive"), L"0000BEEF MY DRIVE"));
    forgetPlace(c, 22621, {});
    CHECK(c.folder == L"D:\\last" && saveChoices(c) && loadChoices().always == c.always && c.always.size() == 1);
    for (auto bad : {L"", L"0 X", L"00000000 X", L"X", L"BEEF", L"0000BEEFF X", L"-000BEEF X", L"0x00BEEF X"}) CHECK(saveSetting(L"CopyUsb26100Drive", bad) && loadChoices().always.empty());
    CHECK(saveSetting(L"CopyUsb26100Drive", L"0000beef") && loadChoices().always.size() == 1);
    for (auto bad : {L"E:\\x", L"..\\x", L"\\\\s\\x", L"a?b", L"\\x"}) CHECK(saveSetting(L"CopyUsb26100", bad) && loadChoices().always.empty());
}
TEST(flow_one_copy_to_another_place) {                    // does not lose the saved one
    Folder f(L"flow_places_once");
    auto c = loadChoices();
    const auto saved = at(L"D:\\Repair_Sources\\26200\\Wims", true), once = at(L"E:\\Once", true), without = at(L"D:\\Repair_Sources\\26200\\Wims");
    c.target = Target::Folder, c.folder = L"D:\\last";
    CHECK(!isSaved(c, 26100, saved));
    keepPlace(c, 26100, saved, true);
    CHECK(isSaved(c, 26100, saved) && !isSaved(c, 26100, once) && !isSaved(c, 26100, without) && !isSaved(c, 22621, saved));
    for (auto& other : {once, without}) {                 // another folder, or without the list: this time only
        keepPlace(c, 26100, other, false);
        CHECK(placeFor(c, 26100) == saved && c.folder == L"D:\\last" && placeFor(c, 28000) == at(L"D:\\last"));       // nor is it offered for another Windows
        CHECK(saveChoices(c) && placeFor(loadChoices(), 26100) == saved);
    }
    keepPlace(c, 26100, once, true);                      // checked again: in place of the old one
    CHECK(placeFor(c, 26100) == once && isSaved(c, 26100, once) && c.always.size() == 1);
    forgetPlace(c, 26100, placeFor(c, 26100));
    CHECK(!hasPlace(c, 26100) && placeFor(c, 26100) == at(L"E:\\Once"));
    c.target = Target::Usb;
    const Place drive{L"Wims", false, 22, L"TWO"};
    keepPlace(c, 26100, drive, true);
    CHECK(isSaved(c, 26100, {L"Wims", false, 22, L"RENAMED"}) && !isSaved(c, 26100, {L"Wims", false, 33, L"TWO"}));     // the drive is its number, not its name
    keepPlace(c, 26100, {L"Wims", false, 33, L"ONE"}, false);
    keepPlace(c, 26100, {L"Wims", false, 0, L""}, true);  // a drive that cannot be told from others is not saved, and the saved one stays
    CHECK(placeFor(c, 26100) == drive);
}
TEST(flow_drive_of_a_place) {
    const std::vector<Drive> drives{{L"E:\\", L"ONE", 1, 1, 11}, {L"F:\\", L"TWO", 1, 1, 22}, {L"G:\\", L"TWIN", 1, 1, 22}, {L"H:\\", L"NONE", 1, 1, 0}};
    const Place two{L"x", false, 22, L"TWO"}, gone{L"x", false, 33, L"REPAIR"}, nobody{L"x"};
    CHECK(is(driveFor(two, drives, L"E:\\"), L"F:\\") && is(driveFor(two, drives, L"G:\\"), L"G:\\"));             // whatever its letter is
    CHECK(is(driveFor(nobody, drives, L""), L"E:\\") && is(driveFor(nobody, {}, L""), L""));                       // none was chosen: the first one
    // A chosen one that is gone: never another one in its place, though it has its letter now
    CHECK(is(driveFor(gone, drives, L"E:\\"), L"") && is(driveFor(gone, drives, L""), L"") && is(driveFor(gone, {}, L"Z:\\"), L""));
    CHECK(is(driveFor(nobody, drives, L"H:\\"), L"H:\\") && is(driveFor(nobody, drives, L"Z:\\"), L"Z:\\"));       // without a serial number it is its letter
    CHECK(driveProblem(two, drives, L"F:\\").empty() && driveProblem(nobody, drives, L"H:\\").empty() && driveProblem(nobody, {}, L"").empty());
    CHECK(is(driveProblem(gone, drives, L""), L"The USB drive REPAIR is not plugged in. Plug it in, or choose another one.") && is(driveProblem({L"x", false, 33}, drives, L""), L"The chosen USB drive is not plugged in. Plug it in, or choose another one."));
    CHECK(!driveProblem(nobody, drives, L"Z:\\").empty() && !driveProblem(nobody, drives, L"E:\\").empty());
}
TEST(flow_folder_on_the_drive_that_is_chosen_then) {      // after "Choose its drive there"
    CHECK(is(withoutDrive(L"D:\\Repair\\Wims"), L"Repair\\Wims") && is(withoutDrive(L"d:\\"), L"") && is(withoutDrive(L"Repair"), L"Repair") && is(withoutDrive(L""), L""));
    for (auto still : {L"\\\\server\\x", L"D:x", L"D:"}) CHECK(is(withoutDrive(still), still));       // no folder of a drive: targetProblem says so
}
TEST(flow_places_that_are_damaged) {
    Folder f(L"flow_places_bad");
    CHECK(saveSetting(L"CopyTo", L"folder") && saveSetting(L"CopyFolder", L"E:\\old") && saveSetting(L"CopyShare", L"\\\\s\\old"));        // as an earlier version leaves it
    CHECK(loadChoices().target == Target::Folder && loadChoices().folder == L"E:\\old" && loadChoices().share == L"\\\\s\\old" && loadChoices().always.empty());
    for (auto bad : {L"Wims", L"D:", L"D:x", L"..\\x", L"D:\\a?b", L"D:\\a\\..\\b", L"1"}) CHECK(saveSetting(L"CopyFolder26100", bad) && loadChoices().always.empty());
    CHECK(saveSetting(L"CopyShare26100", L"D:\\x") && loadChoices().always.empty());        // no share
    CHECK(saveSetting(L"CopyFolder26100", L"D:\\x") && saveSetting(L"CopyFolder26100List", L"yes"));
    CHECK(loadChoices().always.size() == 1 && placeFor(loadChoices(), 26100) == at(L"D:\\x"));
    CHECK(saveSetting(L"CopyFolder99", L"D:\\x") && loadChoices().always.size() == 1);
}
TEST(flow_words) {
    CHECK(mbText(8452ull << 20) == L"8,452" && mbText(0) == L"0" && mbText(1) == L"1" && mbText(1234567ull << 20) == L"1,234,567");
    CHECK(dayText(L"2026-12-09", kNow) == L"9 Dec" && dayText(L"2025-06-07", kNow) == L"7 Jun 2025" && dayText(L"soon", kNow) == L"soon");
    auto at = [](WORD y, WORD m, WORD d, WORD h, WORD min) { SYSTEMTIME t{y, m, 0, d, h, min, 0, 0}, utc; FILETIME f; TzSpecificLocalTimeToSystemTime(nullptr, &t, &utc); SystemTimeToFileTime(&utc, &f); return (int64_t)f.dwHighDateTime << 32 | f.dwLowDateTime; };
    CHECK(is(whenText(at(2026, 12, 9, 9, 36), kNow), L"9 Dec 9:36 AM") && is(whenText(at(2025, 6, 7, 0, 5), kNow), L"7 Jun 2025 12:05 AM") && is(whenText(at(2026, 12, 23, 12, 0), kNow), L"Today 12:00 PM") && whenText(0, kNow).empty());
    CHECK(dayOf(L"9 Dec 9:36 AM") == L"9 Dec" && dayOf(L"7 Jun 2025 12:05 AM") == L"7 Jun 2025" && dayOf(L"Today 12:00 PM") == L"Today" && dayOf(L"").empty());
    CHECK(lastedText(41 * 60000 + 5) == L"41 minutes" && lastedText(5000) == L"5 seconds" && lastedText(60000) == L"1 minute" && lastedText(1000) == L"1 second" && lastedText(125 * 60000) == L"2 hours 5 minutes" && lastedText(0) == L"1 second");
    CHECK(shortVersion(L"26100.10248.1.23") == L"26100.10248" && shortVersion(L"4.8.10011.1") == L"4.8.10011" && shortVersion(L"5") == L"5");
    CHECK(familyOf(26300) == 26100 && familyOf(26100) == 26100 && familyOf(28000) == 28000 && buildOf(kPro) == L"26300.10248");
    CHECK(updatesFolder(kPro) == L"11.26100.x64" && updatesFolder(edition(L"Professional", L"Windows 11 Pro", 28000, 1)) == L"11.28000.x64" && updatesFolder(edition(L"Professional", L"Windows 10 Pro", 19045, 1)) == L"10.19041.x64");
    for (auto yes : {L"11.26100.x64", L"10.19045.x86", L"12.30000.ARM64"}) CHECK(isUpdatesFolder(yes));
    for (auto no : {L"", L"sub", L"11.26100", L"11.26100.x64.old", L"11.26100.x64 (1)"}) CHECK(!isUpdatesFolder(no));
}
TEST(flow_questions) {
    for (auto b : {Busy::Stage, Busy::Build, Busy::Copy, Busy::Download}) for (bool closing : {false, true}) {
        auto q = stopQuestion(b, closing);
        CHECK(!q.main.empty() && !q.more.empty() && !q.retry && (q.main.find(L"close") != q.main.npos) == closing);
    }
}
TEST(flow_folders_of_the_program) {                       // only the default ones get rights of their own
    Folder f(L"flow_own");
    const auto c = loadChoices();
    CHECK(is(ownFolderOf(c.work), folderOf(c.work)) && ownFolderOf(c.saveIn) == folderOf(c.work) && ownFolderOf(c.downloads) == folderOf(c.downloads) && ownFolderOf(c.work) != ownFolderOf(c.downloads));
    for (auto& mine : {std::wstring(L"D:\\Work"), std::wstring(L"D:\\Work\\x"), folderOf(c.work), c.work + L"\\sub", c.work + L"2", std::wstring()}) CHECK(ownFolderOf(mine).empty());
    Progress p;
    CHECK_NOTHROW((guardOwn({L"D:\\Work", L""}, p), 0));
}
TEST(flow_rights_of_the_default_folders) {                // in a folder in the place of the drive, never on that of this PC
    Folder f(L"flow_rights");
    const auto dir = freshDir(L"flow_rights_drive");
    wchar_t system[8];
    GetEnvironmentVariableW(L"SystemDrive", system, 8);
    CHECK(SetEnvironmentVariableW(L"SystemDrive", dir.c_str()));
    const auto c = loadChoices();
    Progress p;
    std::vector<std::wstring> lines;
    p.log = [&](const std::wstring& line) { lines.push_back(line); };
    std::filesystem::create_directories(dir + L"\\WinSxSForge\\Work\\11.26100.x64");       // of an earlier version
    const bool here = c.work.starts_with(dir);
    std::vector<std::wstring> warned, remarks;
    p.warn = [&](const std::wstring& text) { warned.push_back(text); };
    const auto theirs = dir + L"\\WinSxSForge\\Work\\theirs";              // with "owner rights" it cannot be repaired, as if it were another user's
    putFile(theirs, "x");
    CHECK(_wsystem((L"icacls \"" + theirs + L"\" /inheritance:r /grant *S-1-3-4:R >nul").c_str()) == 0);
    if (here) guardOwn({c.work, c.downloads, c.saveIn}, p), remarks = guardOwn({c.saveIn}, p);
    CHECK(warned.size() == 1 && remarks == warned && warned[0].find(L"Another user") == 0 && warned[0].ends_with(L"\\WinSxSForge\\Work\\theirs"));                // and it is said again, for the next build
    CHECK(here && lines.size() == 1 && lines[0].ends_with(L"in it: 3") && std::filesystem::exists(dir + L"\\Temp\\WinSxSForge") && !std::filesystem::exists(dir + L"\\WinSxSForge\\WIM"));
    CHECK(SetEnvironmentVariableW(L"SystemDrive", system));
}
TEST(flow_settings_that_cannot_be_used) {                 // edited by hand, or from a program that is newer
    Folder f(L"flow_broken");
    const auto good = loadChoices();
    wchar_t windows[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    for (auto bad : {std::wstring(L"Work"), std::wstring(L"D:\\a?b"), std::wstring(windows) + L"\\x"}) CHECK(saveSetting(L"WorkFolder", bad) && loadChoices().work == good.work);
    CHECK(saveSetting(L"DownloadsFolder", L"x") && saveSetting(L"SaveIn", L"D:") && loadChoices().downloads == good.downloads && loadChoices().saveIn == good.saveIn);
    CHECK(saveSetting(L"WorkFolder", L"D:\\W") && saveSetting(L"DownloadsFolder", L"D:\\w") && loadChoices().work == L"D:\\W" && loadChoices().downloads == good.downloads);
}
TEST(flow_older_dotnet) {
    ImageDetails d;
    d.readable = true;
    d.updates = {{L"Package_for_DotNetRollup_481", L"KB5137299", L".NET Framework Update", L"10.0.9334.1", PackageState::Installed}};
    auto rows = foundRows({entry(L"2026-11 NET", L"KB5130000", 0, "2026-11-09", {}, false, true)}, kPro, &d, {}, {});
    CHECK(rows[0].can() && rows[0].ticked && rows[0].older);
    CHECK(foundRows({entry(L"2026-12 NET", L"KB5140000", 0, "2026-12-20", {}, false, true)}, kPro, &d, {}, {})[0].ticked);
}
TEST(flow_space_to_stage) {
    CHECK(spaceToStage(1000, 0) == 1000 + wimSpaceFor(1000));
    CHECK(spaceToStage(1000, 1000) == wimSpaceFor(1000));  // the folder that is there goes first
    CHECK(spaceToStage(1000, 900) == 100 + wimSpaceFor(1000) && spaceToStage(1000, 5000) == wimSpaceFor(1000));
}
TEST(flow_lists_are_kept_whole) {
    Folder f(L"flow_list");
    CHECK(loadList(L"images.txt").empty());
    saveList(L"images.txt", "a");
    saveList(L"images.txt", "bc");
    CHECK(loadList(L"images.txt") == "bc" && !present(settingsDir() + L"\\images.txt" + kPart));
    HANDLE h = CreateFileW((settingsDir() + L"\\images.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK_THROWS(loadList(L"images.txt"));                // not taken for an empty one
    CloseHandle(h);
}
TEST(flow_copy_retire_and_winpe) {
    Folder f(L"flow_retire");
    Choices c = loadChoices();
    c.target = Target::Share;
    Place p{L"\\\\server\\share\\Wims", true, 0, L"", true, true};
    keepPlace(c, 26100, p, true);
    CHECK(isSaved(c, 26100, p));
    p.retire = false;
    CHECK(!isSaved(c, 26100, p));
    p.retire = true;
    CHECK(saveChoices(c));
    auto loaded = loadChoices();
    auto got = placeFor(loaded, 26100);
    CHECK(got.dir == p.dir && got.list && got.retire && got.winpeScript);
    CHECK(dismCommandFor(RepairMode::Online, L"F:\\a.wim") == dismFor(L"F:\\a.wim"));
    CHECK(dismCommandFor(RepairMode::WinPe, L"F:\\a.wim").find(L"/Image:D:\\") != std::wstring::npos);
    CHECK(dismCommandFor(RepairMode::WinPe, L"F:\\a.wim").find(L"/ScratchDir:") != std::wstring::npos);
    CHECK(dismCommandFor(RepairMode::Mounted, L"F:\\a.wim").find(L"/Image:C:\\Mount") != std::wstring::npos);
    CHECK(dismHelpFor(RepairMode::WinPe).find(L"/offbootdir=") != std::wstring::npos);
    CHECK(winpeRepairScript().find("WinSxSForge WinPE offline repair helper") != std::string::npos);
    CHECK(winpeRepairScript().find("/ScratchDir:") != std::string::npos);
    CHECK(winpeRepairScript().find("/offbootdir=") != std::string::npos);
}
