#include "fakes.h"
#include "cleanup.h"
#include "loader.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <thread>
using namespace forge;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

using Names = std::vector<std::wstring>;

static std::wstring comp(const std::wstring& name, uint32_t n, const std::wstring& language = L"none", const std::wstring& version = L"10.0.26100") {
    return L"amd64_" + name + L"_31bf3856ad364e35_" + version + L"." + std::to_wstring(n) + L"_" + language + L"_0123456789abcdef";
}
static SourceIndex::Item item(const std::wstring& folder) {
    auto c = *parseComponent(folder);
    return {folder, c.name, c.arch, c.language, c.version, 10};
}
static SourceIndex indexOf(const Names& folders) {
    SourceIndex s;
    for (auto& f : folders) s.items.push_back(item(f));
    s.otherBytes = 5;
    return s;
}
static SourceIndex versionsOfA(std::initializer_list<uint32_t> versions) {
    Names names;
    for (auto n : versions) names.push_back(comp(L"a", n));
    return indexOf(names);
}
static Row row(const std::wstring& build, const std::wstring& edition) { return {build, edition, L"2026-12-16 10:00", 1, 0, 0, L"1", L"D:\\a", build + edition}; }
static Names sorted(Names n) { std::ranges::sort(n); return n; }
static bool removes(const CleanPlan& p, const Names& expected) {
    if (sorted(p.remove) == sorted(expected)) return true;
    for (auto& r : p.remove) printf("  removes %s\n", utf8(r).c_str());
    return false;
}

TEST(keep_rules) {
    History h(freshDir(L"keep_rules"));
    h.add(row(L"26200.7000", L"Professional"), {});
    auto plan = planKeep(versionsOfA({1, 1591, 1742, 5000, 6000, 7000, 8000}), h, 26100, {7000});
    CHECK(removes(plan, {comp(L"a", 5000), comp(L"a", 8000)}));      // kept: the oldest, the checkpoint's two, the two newest up to 7000
    CHECK(plan.removeBytes == 20 && plan.keepBytes == 5 * 10 + 5 && plan.missing.empty());
    // Below 1742 only the oldest and the two newest
    CHECK(removes(planKeep(versionsOfA({1, 1000, 1150, 1591, 1742, 7000}), h, 26100, {7000}), {comp(L"a", 1000), comp(L"a", 1150)}));
    // A family without a checkpoint: the oldest and the two newest
    History other(freshDir(L"keep_rules_28000"));
    other.add(row(L"28000.2000", L"Professional"), {});
    auto v = [](uint32_t n) { return comp(L"a", n, L"none", L"10.0.28000"); };
    CHECK(removes(planKeep(indexOf({v(1), v(1500), v(1700), v(1800), v(2000)}), other, 28000, {2000}), {v(1500), v(1700)}));
}

TEST(keep_reverse) {                                      // an older update came later: the oldest version is not the one that leads back to the original
    History h(freshDir(L"keep_reverse"));
    h.add(row(L"26200.6000", L"KB5000001"), {});
    auto s = versionsOfA({2000, 4000, 4349, 4500, 5000, 6000});
    CHECK(removes(planKeep(s, h, 26100, {6000}), {comp(L"a", 4000), comp(L"a", 4349), comp(L"a", 4500)}));
    s.items[2].reverse = s.items[3].reverse = true;
    CHECK(removes(planKeep(s, h, 26100, {6000}), {comp(L"a", 4000), comp(L"a", 4500)}));       // the oldest of those that have one
}

TEST(keep_several_builds) {
    History h(freshDir(L"keep_several"));
    for (auto b : {L"26200.5000", L"26200.6000", L"26200.7000", L"26200.8000"}) h.add(row(b, L"Professional"), {});
    CHECK(removes(planKeep(versionsOfA({1, 3000, 4000, 5000, 6000, 7000, 8000}), h, 26100, {5000, 8000}), {comp(L"a", 3000), comp(L"a", 6000)}));
}

TEST(keep_list) {
    History h(freshDir(L"keep_list"));
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 5000)});
    CHECK(removes(planKeep(versionsOfA({1, 5000, 6000, 7000, 8000}), h, 26100, {8000}), {comp(L"a", 6000), comp(L"a", 7000), comp(L"a", 8000)}));
}

TEST(keep_patch_list) {
    auto versions = versionsOfA({1, 5000, 6000, 7000, 8000});
    History h(freshDir(L"keep_patch_list"));
    h.add(row(L"26100.8000", L"KB5000001"), {comp(L"a", 8000), comp(L"a", 5000)});
    CHECK(removes(planKeep(versions, h, 26100, {8000}), {comp(L"a", 6000)}));                  // rule 2 as well as the list
    // Image and patch of one build, both with a list: the image is exact, the list of the patch counts too
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 6000)});
    CHECK(removes(planKeep(versions, h, 26100, {8000}), {comp(L"a", 7000)}));
}

TEST(keep_no_list_beside_a_list) {                        // one row of the build has no list: rule 2 for the whole build
    auto versions = versionsOfA({1, 5000, 6000, 7000, 8000});
    for (auto edition : {L"Enterprise", L"KB5000001"}) {
        History h(freshDir(L"keep_no_list"));
        h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 5000)});
        h.add(row(L"26100.8000", edition), {});
        CHECK(removes(planKeep(versions, h, 26100, {8000}), {comp(L"a", 6000)}));
    }
}

TEST(keep_list_names_case) {
    History h(freshDir(L"keep_list_case"));
    auto upper = comp(L"a", 5000);
    std::ranges::transform(upper, upper.begin(), towupper);
    h.add(row(L"26200.8000", L"Professional"), {upper});
    CHECK(removes(planKeep(versionsOfA({1, 5000, 8000}), h, 26100, {8000}), {comp(L"a", 8000)}));
}

TEST(keep_shortened) {                                    // the folder names differ only in version and hash, the full names do too
    History h(freshDir(L"keep_shortened"));
    h.add(row(L"26200.8000", L"Professional"), {});
    auto folder = [](uint32_t n) { return comp(L"microsoft-windows-c...main.resources", n); };
    auto s = indexOf({folder(1), folder(3000), folder(4000), folder(5000), folder(6000)});
    for (size_t i : {0, 1, 2}) s.items[i].fullName = L"microsoft-windows-camera-main.resources_31bf3856ad364e35";
    for (size_t i : {3, 4}) s.items[i].fullName = L"microsoft-windows-clock-main.resources_31bf3856ad364e35";
    CHECK(removes(planKeep(s, h, 26100, {8000}), {}));     // as one component, 3000 and 4000 would go
    for (auto& i : s.items) i.fullName = L"microsoft-windows-camera-main.resources_31bf3856ad364e35";
    CHECK(removes(planKeep(s, h, 26100, {8000}), {folder(3000), folder(4000)}));
    // Languages are shortened too: az-..-az is Latin and Cyrillic
    for (size_t i : {1, 2}) s.items[i].language = L"az-latn-az";
    CHECK(removes(planKeep(s, h, 26100, {8000}), {}));
    for (auto& i : s.items) i.language = L"none";
    for (size_t i : {1, 2}) s.items[i].arch = L"wow64";
    CHECK(removes(planKeep(s, h, 26100, {8000}), {}));
}

TEST(keep_versions_side_by_side) {                        // common controls 5.82 and 6.0 are used at the same time
    History h(freshDir(L"keep_side_by_side"));
    h.add(row(L"26200.8000", L"Professional"), {});
    auto old = [](uint32_t n) { return comp(L"controls", n, L"none", L"5.82.26100"); };
    auto now = [](uint32_t n) { return comp(L"controls", n, L"none", L"6.0.26100"); };
    CHECK(removes(planKeep(indexOf({old(1), old(5000), old(6000), old(7000), now(1), now(5000), now(6000), now(7000)}), h, 26100, {8000}), {old(5000), now(5000)}));
}

TEST(keep_same_version_twice) {                           // two folders of one version count as one version
    History h(freshDir(L"keep_twice"));
    h.add(row(L"26200.8000", L"Professional"), {});
    auto twin = [](uint32_t n) { auto c = comp(L"a", n); c.back() = L'0'; return c; };
    CHECK(removes(planKeep(indexOf({comp(L"a", 1), comp(L"a", 5000), comp(L"a", 6000), twin(6000), comp(L"a", 7000), twin(7000)}), h, 26100, {8000}), {comp(L"a", 5000)}));
}

TEST(keep_other) {
    History h(freshDir(L"keep_other"));
    h.add(row(L"26200.8000", L"Professional"), {});
    Names names{comp(L"a", 1), comp(L"a", 8000)};
    for (uint32_t n : {1, 2, 3, 4}) {
        names.push_back(comp(L"net", n, L"none", L"4.0.15920"));
        names.push_back(comp(L"b", n, L"none", L"10.0.27000"));
        names.push_back(comp(L"long..name", 3000 + n));
    }
    auto s = indexOf(names);
    for (auto& i : s.items) if (i.folder.find(L"..") != i.folder.npos) i.fullName.clear();      // its manifest cannot be read
    CHECK(removes(planKeep(s, h, 26100, {8000}), {}));
}

TEST(keep_nothing) {
    History h(freshDir(L"keep_nothing"));
    h.add(row(L"26200.8000", L"Professional"), {});
    h.add(row(L"26100.1742", L"KB5043080"), {});
    auto s = versionsOfA({1, 8000});
    CHECK_THROWS(planKeep(s, h, 26100, {}));
    CHECK(has(message([&] { planKeep(s, h, 26100, {8000, 7000}); }), "7000"));                 // not loaded
    CHECK_THROWS(planKeep(s, h, 26100, {1742}));                                               // the checkpoint is no build to keep
    CHECK_THROWS(planKeep({}, h, 26100, {8000}));                                              // nothing would be left
    CHECK_NOTHROW(planKeep(s, h, 26100, {8000}));
}

TEST(keep_missing) {                                      // by build, and then the list is not trusted alone
    History h(freshDir(L"keep_missing"));
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 5000), comp(L"gone", 8000), comp(L"gone", 1)});
    h.add(row(L"26100.8000", L"KB5000001"), {comp(L"gone", 1), comp(L"a", 8000)});
    h.add(row(L"26200.7000", L"Professional"), {comp(L"a", 5000), comp(L"gone", 7000)});
    h.add(row(L"26200.6000", L"Professional"), {comp(L"not-asked", 6000)});
    auto plan = planKeep(versionsOfA({1, 4000, 5000, 6000, 7000, 8000}), h, 26100, {7000, 8000});
    CHECK(plan.missing == (std::map<uint32_t, size_t>{{7000, 1}, {8000, 2}}));
    CHECK(removes(plan, {comp(L"a", 4000)}));
}

TEST(keep_damaged_list) {                                 // whatever happened to the list, the build itself stays
    Names names;
    for (auto c : {L"microsoft-windows-ntdll", L"a"}) for (uint32_t n : {1, 5000, 6000, 7000, 8000}) names.push_back(comp(c, n));
    auto index = indexOf(names);
    auto root = freshDir(L"keep_damaged_list");
    History h(root);
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 8000), comp(L"microsoft-windows-ntdll", 8000)});
    auto removed = [&](uint32_t n) { return Names{comp(L"a", n), comp(L"microsoft-windows-ntdll", n)}; };
    auto exact = removed(5000);
    for (uint32_t n : {6000, 7000}) for (auto& f : removed(n)) exact.push_back(f);
    CHECK(removes(planKeep(index, h, 26100, {8000}), exact));
    auto file = root + L"\\builds\\26200.8000Professional.txt";
    auto b = readFile(file);
    const std::string good(b.begin(), b.end());
    auto line = good.find('\n') + 1;
    auto changed = good;
    changed[good.find(".8000_")+ 1] = '5';                // a@5000: there, but not what the build has
    auto expected = removed(5000);
    for (auto& f : removed(6000)) expected.push_back(f);
    for (auto& text : std::vector<std::string>{std::string(good.size(), '\0'), good.substr(0, line + 30), good.substr(0, line), good.substr(0, 2 * line + 14), good.substr(0, good.size() - 1), ""}) {
        putFile(file, text);
        CHECK(removes(planKeep(index, h, 26100, {8000}), expected));
    }
    putFile(file, changed);                               // the name it turned into stays as well
    CHECK(removes(planKeep(index, h, 26100, {8000}), {comp(L"microsoft-windows-ntdll", 5000), comp(L"a", 6000), comp(L"microsoft-windows-ntdll", 6000)}));
    putFile(file, good);
    index.items.pop_back();                               // a@8000 is on the list but not in the source
    expected = removed(5000);
    expected.push_back(comp(L"microsoft-windows-ntdll", 6000));
    CHECK(removes(planKeep(index, h, 26100, {8000}), expected));
}

TEST(keep_guard) {                                        // finds a wrong plan whatever planKeep thought
    auto index = indexOf({comp(L"a", 1), comp(L"a", 7000), comp(L"a", 8000), comp(L"b", 1), comp(L"b", 7000)});
    auto root = freshDir(L"keep_guard");
    History h(root);
    auto guard = [&](const Names& remove) { return message([&] { checkPlan(index, h, 26100, {8000}, remove); }); };
    auto loses = [&](const std::wstring& name) { return has(guard({name}), utf8(name).c_str()); };
    h.add(row(L"26200.8000", L"Professional"), {});       // no list
    CHECK(loses(comp(L"a", 8000)) && loses(comp(L"b", 7000)));
    CHECK(guard({comp(L"a", 7000)}) == "(no Error)");
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 7000), comp(L"b", 1)});             // exact
    CHECK(guard({comp(L"a", 8000), comp(L"b", 7000)}) == "(no Error)");
    CHECK(loses(comp(L"a", 7000)));
    auto file = root + L"\\builds\\26200.8000Professional.txt";
    auto b = readFile(file);
    putFile(file, std::string(b.begin(), b.end() - 1));   // damaged
    CHECK(loses(comp(L"a", 8000)) && loses(comp(L"a", 7000)));
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 7000), comp(L"gone", 1)});          // not all of it is here
    CHECK(loses(comp(L"a", 8000)));
    h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 7000)});
    CHECK(guard({comp(L"a", 8000)}) == "(no Error)");
    h.add(row(L"26300.8000", L"Enterprise"), {});         // another row of that number, without a list
    CHECK(loses(comp(L"a", 8000)));
    History patch(freshDir(L"keep_guard_patch"));         // the list of a patch alone never says it all
    patch.add(row(L"26100.8000", L"KB5000001"), {comp(L"a", 7000)});
    CHECK(has(message([&] { checkPlan(index, patch, 26100, {8000}, {comp(L"b", 7000)}); }), "8000"));
}

TEST(levels) {
    auto root = freshDir(L"levels");
    CHECK(loadedLevels(History(root)).empty());           // Review Focus 5: no builds.csv
    fs::copy_file(std::wstring(wide(FIXTURE_DIR)) + L"\\builds.csv", root + L"\\builds.csv");
    History h(root);
    h.add(row(L"26100.1742", L"KB5043080"), {});
    auto levels = loadedLevels(h);
    CHECK(levels.size() == 18 && levels[0] == 10251 && levels[1] == 10248 && levels[2] == 9974 && levels.back() == 6899);
    CHECK(std::ranges::count(levels, 1742u) == 0 && std::ranges::count(levels, 9366u) == 0);
}

// ---- With files ----

static std::string identity(const std::string& name, const std::string& language) {
    return "<assembly><assemblyIdentity name=\"" + name + "\" version=\"1\" language=\"" + language + "\" publicKeyToken=\"31bf3856ad364e35\" /></assembly>";
}
static void addComponent(const std::wstring& root, const std::wstring& folder, const std::string& manifest = "<assembly />") {
    putFile(root + L"\\WinSxS\\" + folder + L"\\sub\\a.dll", "12345");
    putFile(root + L"\\WinSxS\\Manifests\\" + folder + L".manifest", manifest);
}

TEST(index_source) {
    auto root = freshDir(L"index_source");
    Progress p;
    RepairSource s(root, p);
    addComponent(root, comp(L"plain", 1), "123");
    putFile(root + L"\\WinSxS\\SettingsManifests\\" + comp(L"plain", 1) + L".manifest", "1234");
    putFile(root + L"\\WinSxS\\Manifests\\" + comp(L"no-folder", 2) + L".manifest", "12");
    putFile(root + L"\\WinSxS\\" + comp(L"no-manifest", 3) + L"\\a.dll", "1");
    addComponent(root, comp(L"long..name", 4, L"az-..-az"), identity("The-Long-Name", "az-Latn-AZ"));
    addComponent(root, comp(L"long..name", 5), identity("The-Long-Name", "neutral"));
    addComponent(root, comp(L"long..name", 6), "DCM\x01 damaged");
    putFile(root + L"\\WinSxS\\" + comp(L"long..name", 7) + L"\\a.dll", "1");
    addComponent(root, comp(L"long..name", 8), "<assembly />");
    addComponent(root, comp(L"back", 9));
    putFile(root + L"\\WinSxS\\" + comp(L"back", 9) + L"\\R\\sub\\a.dll", "1");
    addComponent(root, comp(L"no-back", 10));             // only a folder r directly in the component counts
    putFile(root + L"\\WinSxS\\" + comp(L"no-back", 10) + L"\\sub\\r\\a.dll", "1");
    putFile(root + L"\\WinSxS\\" + comp(L"no-back", 10) + L"\\r.dll", "1");
    putFile(root + L"\\WinSxS\\Catalogs\\c.cat", "1234567");
    putFile(root + L"\\WinSxS\\Manifests\\odd.manifest", "12345678");
    putFile(root + L"\\WinSxS\\Other\\x", "123");
    size_t steps = 0;
    p.step = [&](const std::wstring&, uint64_t, uint64_t) { steps++; };
    auto index = indexSource(s, p);
    CHECK(steps > 0);
    std::map<uint32_t, SourceIndex::Item> by;
    for (auto& i : index.items) by[i.version.v[3]] = i;
    CHECK(index.items.size() == 10 && by.size() == 10);
    for (auto& [n, i] : by) CHECK(i.reverse == (n == 9));
    CHECK(by[1].folder == comp(L"plain", 1) && by[1].fullName == L"plain_31bf3856ad364e35" && by[1].arch == L"amd64" && by[1].language == L"none" && by[1].bytes == 5 + 3 + 4);
    CHECK(by[2].fullName == L"no-folder_31bf3856ad364e35" && by[2].bytes == 2);
    CHECK(by[3].fullName == L"no-manifest_31bf3856ad364e35" && by[3].bytes == 1);
    CHECK(by[4].fullName == L"The-Long-Name_31bf3856ad364e35" && by[4].language == L"az-Latn-AZ");
    CHECK(by[5].fullName == L"The-Long-Name_31bf3856ad364e35" && by[5].language == L"none");
    for (uint32_t n : {6, 7, 8}) CHECK(by[n].fullName.empty());
    CHECK(index.otherBytes == 7 + 8 + 3);
    // A folder that cannot be opened: its component stays, whatever its name says
    auto icacls = [&](const wchar_t* args) { return _wsystem((L"icacls.exe \"" + root + L"\\WinSxS\\" + comp(L"plain", 1) + L"\" " + args + L" >nul").c_str()) == 0; };
    CHECK(icacls(L"/deny *S-1-1-0:(RD)"));
    auto denied = indexSource(s, p);
    CHECK(icacls(L"/remove:d *S-1-1-0"));
    for (auto& i : denied.items) if (i.folder == comp(L"plain", 1)) CHECK(i.fullName.empty());
    p.cancel = true;
    CHECK_THROWS_AS(indexSource(s, p), Cancelled);
}

// ntdll, a and b at 1, 5000, 7000 and 8000; b has no folders. Keeping 7000 removes 8000 of each
struct Small {
    std::wstring root;
    Progress p;
    explicit Small(const wchar_t* name) : root(freshDir(name)) {
        for (uint32_t n : {1, 5000, 7000, 8000}) {
            addComponent(root, comp(L"microsoft-windows-ntdll", n));
            addComponent(root, comp(L"a", n));
            putFile(root + L"\\WinSxS\\SettingsManifests\\" + comp(L"a", n) + L".manifest", "s");
            putFile(root + L"\\WinSxS\\Manifests\\" + comp(L"b", n) + L".manifest", "m");
        }
        putFile(root + L"\\WinSxS\\Catalogs\\c.cat", "catalog");
        History h(root);
        h.add(row(L"26200.7000", L"Professional"), {});
        h.add(row(L"26200.8000", L"Professional"), {comp(L"a", 8000)});
        h.add(row(L"26100.1742", L"KB5043080"), {});
        h.add(row(L"10.0.9366.1", L"KB5000002"), {});
    }
    void keep(const std::set<uint32_t>& ticked = {7000}) {
        RepairSource s(root, p);
        applyKeep(s, planKeep(indexSource(s, p), s.history(), s.family(), ticked), ticked, p);
    }
    void finish() { History h(root); finishKeep(root, h, p); }
};
// Every file below root with its content
static std::map<std::wstring, std::string> all(const std::wstring& root) {
    std::map<std::wstring, std::string> files;
    for (auto& [path, size] : filesUnder(root)) { auto b = readFile(root + L"\\" + path); files[path] = {b.begin(), b.end()}; }
    return files;
}
struct Stopped {};
static Names editions(const std::wstring& root) {
    Names n;
    for (auto& r : History(root).rows()) n.push_back(r.edition + L" " + r.build);
    return n;
}

TEST(clean_apply) {
    Small t(L"clean_apply");
    auto before = all(t.root + L"\\WinSxS");
    t.keep();
    auto expected = before;
    std::erase_if(expected, [](auto& f) { return f.first.find(L".8000_") != f.first.npos; });
    CHECK(before.size() - expected.size() == 2 + 3 + 1);
    CHECK(all(t.root + L"\\WinSxS") == expected);
    CHECK(!fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)) && fs::exists(t.root + L"\\WinSxS\\Catalogs\\c.cat"));
    CHECK(editions(t.root) == (Names{L"Professional 26200.7000", L"KB5043080 26100.1742", L"KB5000002 10.0.9366.1"}));
    CHECK(!fs::exists(t.root + L"\\_removed") && !fs::exists(t.root + L"\\builds\\26200.8000Professional.txt"));
    t.keep();                                             // nothing more to remove
    CHECK(all(t.root + L"\\WinSxS") == expected);
}

TEST(clean_interrupted) {
    Small whole(L"clean_whole");
    Names points;
    {
        Fault f([&](const std::wstring& n) { if (n.starts_with(L"clean-")) points.push_back(n); });
        whole.keep();
    }
    auto expected = all(whole.root);
    for (auto name : {L"clean-planned", L"clean-moving", L"clean-moved", L"clean-history", L"clean-done", L"clean-deleting"}) CHECK(std::ranges::count(points, name) > 0);
    CHECK(std::ranges::count(points, L"clean-moving") == 6);
    for (size_t stop = 0; stop < points.size(); stop++) {
        Small t(L"clean_interrupted");
        size_t at = 0;
        Fault f([&](const std::wstring& n) { if (n.starts_with(L"clean-") && at++ == stop) throw Stopped(); });
        CHECK_THROWS_AS(t.keep(), Stopped);
        at = 0;                                           // and once more, one step further
        try { t.finish(); } catch (const Stopped&) {}
        t.finish();
        CHECK(all(t.root) == expected);
        CHECK(!fs::exists(t.root + L"\\_removed"));
    }
}

TEST(clean_not_planned_yet) {                             // stopped before plan.txt was in place: nothing had moved
    Small t(L"clean_not_planned");
    auto before = all(t.root);
    putFile(t.root + L"\\_removed\\plan.txt.tmp", "7000\nhalf a pl");
    t.finish();
    CHECK(all(t.root) == before && !fs::exists(t.root + L"\\_removed"));
    t.finish();
    CHECK(all(t.root) == before);
}

TEST(clean_pending) {                                     // what is left to do counts before any new plan, also while the folder stays open
    Small t(L"clean_pending");
    RepairSource s(t.root, t.p);
    {
        auto plan = planKeep(indexSource(s, t.p), s.history(), s.family(), {7000});
        Fault f([&](const std::wstring& n) { if (n == L"clean-moving") throw Stopped(); });
        CHECK_THROWS_AS(applyKeep(s, plan, {7000}, t.p), Stopped);
    }
    CHECK(has(message([&] { indexSource(s, t.p); }), "has not finished"));
    fs::rename(t.root + L"\\_removed\\plan.txt", t.root + L"\\elsewhere");
    CHECK(has(message([&] { indexSource(s, t.p); }), "has not finished"));
    fs::rename(t.root + L"\\elsewhere", t.root + L"\\_removed\\plan.txt");
    // A plan for a build the earlier one removes is refused, and the earlier one can still be finished
    CleanPlan nothing;
    nothing.rows = planKeep(versionsOfA({1, 7000, 8000}), s.history(), 26100, {7000}).rows;
    CHECK(has(message([&] { applyKeep(s, nothing, {8000}, t.p); }), "8000"));
    CHECK(editions(t.root).size() == 4 && fs::exists(t.root + L"\\_removed\\plan.txt"));
    CHECK_NOTHROW(applyKeep(s, nothing, {7000}, t.p));
    CHECK(editions(t.root).size() == 3 && !fs::exists(t.root + L"\\_removed"));
    CHECK(fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 7000)));
}

TEST(clean_damaged_plan) {
    Small t(L"clean_damaged");
    auto good = utf8(comp(L"a", 8000)) + "\n";
    std::string many;                                     // lines far longer than any real one
    for (int i = 0; i < 200000; i++) many += "7000,";
    for (auto& plan : std::vector<std::string>{"", "7000", "\n" + good, "x\n" + good, "7000,\n" + good, good, "7000\n" + good + "Manifests\n", "7000\n" + good + "..\\..\\x\n",
                             "7000\n" + good + "amd64_a_1\\..\\..\\..\\x_10.0.26100.8000_none_0123456789abcdef\n", "7000\n" + good + utf8(comp(L"a", 1)) + "\\sub\n",
                             "7000\namd64_a\\b_10.0.26100.8000_none_0123456789abcdef\n", "7000\n" + good + utf8(comp(L"a", 7000)).substr(0, 40), "6000\n" + good,
                             "7000\n" + good + "\n", "7000\n" + good + std::string(40, '\0'),
                             "7000\n" + std::string(1 << 20, '_') + "\n", many + "7000\n" + good}) {
        putFile(t.root + L"\\_removed\\plan.txt", withChecksum(plan));
        putFile(t.root + L"\\_removed\\x\\a.dll", "x");
        auto before = all(t.root);
        auto text = message([&] { t.finish(); });
        CHECK(has(text, "_removed\\plan.txt") && has(text, "Move only that file somewhere else"));
        CHECK(all(t.root) == before);
    }
}

// The real plan, stopped after the first rename, then changed in ways that still look like a plan
TEST(clean_changed_plan) {
    for (int damage = 0; damage < 5; damage++) {
        Small t(L"clean_changed");
        {
            Fault f([&](const std::wstring& n) { if (n == L"clean-moving") throw Stopped(); });
            CHECK_THROWS_AS(t.keep(), Stopped);
        }
        auto file = t.root + L"\\_removed\\plan.txt";
        auto b = readFile(file);
        std::string plan(b.begin(), b.end());
        auto name = utf8(comp(L"a", 8000));
        if (damage == 0) plan.replace(plan.find(name), name.size(), utf8(comp(L"a", 7000)));      // a digit: a component of the build to keep
        if (damage == 1) plan.resize(plan.find(name));                                            // cut between two lines
        if (damage == 2) plan.resize(plan.size() - 65);                                           // without the last line
        if (damage == 3) plan.assign(plan.size(), '\0');
        if (damage == 4) plan.erase(plan.find(name), name.size() + 1);
        putFile(file, plan);
        auto before = all(t.root);
        CHECK(has(message([&] { t.finish(); }), "_removed\\plan.txt"));
        CHECK(all(t.root) == before);
    }
}

TEST(clean_plan_deleted) {                                // what the message about a damaged plan tells the user to do
    Small whole(L"clean_plan_deleted_whole");
    auto original = all(whole.root);
    for (size_t stop : {1, 2, 3, 4, 5, 6}) {
        Small t(L"clean_plan_deleted");
        size_t at = 0;
        {
            Fault f([&](const std::wstring& n) { if (n == L"clean-moving" && ++at == stop) throw Stopped(); });
            CHECK_THROWS_AS(t.keep(), Stopped);
        }
        fs::remove(t.root + L"\\_removed\\plan.txt");
        std::wstring warned;
        t.p.warn = [&](const std::wstring& m) { warned += m; };
        at = 0;                                           // putting back can be interrupted too
        {
            Fault f([&](const std::wstring& n) { if (n == L"clean-back") throw Stopped(); });
            CHECK_THROWS_AS(t.finish(), Stopped);
        }
        t.finish();
        CHECK(all(t.root) == original && !fs::exists(t.root + L"\\_removed"));
        CHECK(warned.find(L"put back") != warned.npos);
        t.keep();                                         // and the clean-up can be planned again
        CHECK(!fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)));
    }
}

TEST(clean_half_deleted_stays_away) {                     // rubbish of a finished clean-up is never put back
    Small t(L"clean_half_deleted");
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-deleting") throw Stopped(); });
        CHECK_THROWS_AS(t.keep(), Stopped);
    }
    CHECK(fs::exists(t.root + L"\\_removed"));
    auto before = all(t.root + L"\\WinSxS");
    RepairSource s(t.root, t.p);
    CHECK_NOTHROW(indexSource(s, t.p));
    t.finish();
    CHECK(all(t.root + L"\\WinSxS") == before && !fs::exists(t.root + L"\\_removed"));
}

// The script shares the folder and knows nothing of plans: a load of it can end halfway between two runs of a clean-up
TEST(clean_back_again) {
    Small whole(L"clean_back_again_whole");
    whole.keep();
    auto expected = all(whole.root);
    for (auto name : {L"clean-moving", L"clean-moved", L"clean-history"}) {
        Small t(L"clean_back_again");
        {
            size_t at = 0;
            Fault f([&](const std::wstring& n) { if (n == name && (++at == 3 || n != L"clean-moving")) throw Stopped(); });
            CHECK_THROWS_AS(t.keep(), Stopped);
        }
        addComponent(t.root, comp(L"a", 8000));
        addComponent(t.root, comp(L"microsoft-windows-ntdll", 8000));
        CHECK(message([&] { t.finish(); }) == "(no Error)");
        CHECK(all(t.root) == expected && !fs::exists(t.root + L"\\_removed"));
    }
}

// Keeps 7000, whose exact list does not name ent@7000: that one goes as well
struct Since : Small {
    Since(const wchar_t* name) : Small(name) {
        for (uint32_t n : {1, 7000}) addComponent(root, comp(L"ent", n));
        History(root).add(row(L"26200.7000", L"Professional"), {comp(L"microsoft-windows-ntdll", 7000), comp(L"a", 7000), comp(L"b", 7000)});
    }
    void stopAt(size_t stop) {
        size_t at = 0;
        Fault f([&](const std::wstring& n) { if (n.starts_with(L"clean-") && at++ == stop) throw Stopped(); });
        CHECK_THROWS_AS(keep(), Stopped);
    }
    void load(const std::wstring& build, const std::wstring& edition, const Names& components) {
        for (auto& c : components) addComponent(root, c);
        auto r = row(build, edition);
        r.loaded = L"2026-12-16 11:00";
        History(root).add(r, components);
    }
};

TEST(clean_loaded_since) {                                // the plan knew nothing of that build: undo it, and lose nothing
    Since whole(L"clean_loaded_since");
    auto original = all(whole.root + L"\\WinSxS");
    Names points;
    {
        Fault f([&](const std::wstring& n) { if (n.starts_with(L"clean-")) points.push_back(n); });
        whole.keep();
    }
    CHECK(!fs::exists(whole.root + L"\\WinSxS\\" + comp(L"ent", 7000)));
    const size_t done = std::ranges::find(points, L"clean-done") - points.begin();
    CHECK(std::ranges::count(points, L"clean-moving") == 14 && done == 17);
    struct { const wchar_t *build, *edition; Names components; } loads[] = {
        {L"26300.7000", L"Enterprise", {comp(L"ent", 7000)}},             // the number of the build to keep
        {L"26200.9000", L"Enterprise", {comp(L"ent", 7000)}},
        {L"26200.8000", L"Professional", {comp(L"a", 8000), comp(L"microsoft-windows-ntdll", 8000)}},     // loaded again
        {L"26200.7000", L"Professional", {comp(L"ent", 7000), comp(L"a", 7000), comp(L"microsoft-windows-ntdll", 7000)}}};
    for (auto& load : loads)
        for (size_t stop = 0; stop <= done; stop++) {
            Since t(L"clean_loaded_since");
            t.stopAt(stop);
            t.load(load.build, load.edition, load.components);
            auto rows = editions(t.root);
            std::wstring warned;
            t.p.warn = [&](const std::wstring& m) { warned += m; };
            History h(t.root);                            // ticks that the old plan would refuse
            CHECK(message([&] { finishKeep(t.root, h, t.p, {7000, 8000}); }) == "(no Error)");
            CHECK(editions(t.root) == rows && !fs::exists(t.root + L"\\_removed"));
            for (auto& c : load.components) CHECK(fs::exists(t.root + L"\\WinSxS\\" + c + L"\\sub\\a.dll"));
            if (stop < done) {                            // after that the clean-up had ended, and there is nothing to undo
                CHECK(all(t.root + L"\\WinSxS") == original);
                CHECK(warned.find(load.build) != warned.npos && warned.find(L"undone") != warned.npos && warned.find(L"10.0.9366.1") == warned.npos);
            }
            CHECK(message([&] { t.keep(); }) == "(no Error)");                // a new plan, made with the new build
            CHECK(!fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)));
            if (std::wstring(load.build).ends_with(L".7000")) for (auto& c : load.components) CHECK(fs::exists(t.root + L"\\WinSxS\\Manifests\\" + c + L".manifest"));
        }
}

TEST(clean_undo_interrupted) {                            // the old plan must never be carried out after all
    Since whole(L"clean_undo_interrupted");
    auto original = all(whole.root + L"\\WinSxS");
    for (size_t stop : {15, 16}) {                        // all moved; rows replaced
        Names points;
        for (size_t undoStop = 0; undoStop == 0 || undoStop < points.size(); undoStop++) {
            Since t(L"clean_undo_interrupted");
            t.stopAt(stop);
            t.load(L"26300.7000", L"Enterprise", {comp(L"ent", 7000)});
            auto rows = editions(t.root);
            if (!undoStop) {
                Since u(L"clean_undo_points");
                u.stopAt(stop);
                u.load(L"26300.7000", L"Enterprise", {comp(L"ent", 7000)});
                Fault f([&](const std::wstring& n) { points.push_back(n); });
                u.finish();
                CHECK(points.size() > 14 && points[0] == L"clean-retired" && std::ranges::count(points, L"clean-moving") == 0);
            }
            size_t at = 0;
            {
                Fault f([&](const std::wstring&) { if (at++ == undoStop) throw Stopped(); });
                CHECK_THROWS_AS(t.finish(), Stopped);
            }
            CHECK(message([&] { t.finish(); }) == "(no Error)");
            CHECK(all(t.root + L"\\WinSxS") == original && editions(t.root) == rows && !fs::exists(t.root + L"\\_removed"));
            CHECK(message([&] { t.keep(); }) == "(no Error)");
            CHECK(fs::exists(t.root + L"\\WinSxS\\" + comp(L"ent", 7000)) && !fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)));
        }
    }
}

TEST(clean_put_back_merges) {                             // a component that came back may have fewer files than what was moved away
    const auto c = comp(L"a", 8000), folder = L"WinSxS\\" + c, manifest = L"WinSxS\\Manifests\\" + c + L".manifest", settings = L"WinSxS\\SettingsManifests\\" + c + L".manifest";
    auto prepare = [&](Small& t) {
        putFile(t.root + L"\\" + folder + L"\\b.dll", "b");
        putFile(t.root + L"\\" + folder + L"\\sub\\b.dll", "sub b");
        putFile(t.root + L"\\" + folder + L"\\deep\\er\\c.dll", "c");
        putFile(t.root + L"\\" + folder + L"\\whole.dll", "whole");
        putFile(t.root + L"\\" + folder + L"\\small.dll", "DCS\x01small");
        putFile(t.root + L"\\" + folder + L"\\both.dll", "DCS\x01" "both");
        Fault f([&](const std::wstring& n) { if (n == L"clean-moved") throw Stopped(); });
        CHECK_THROWS_AS(t.keep(), Stopped);
        putFile(t.root + L"\\" + folder + L"\\sub\\a.dll", "newer");
        putFile(t.root + L"\\" + folder + L"\\whole.dll", "DCS\x01whole");
        SetFileAttributesW((t.root + L"\\" + folder + L"\\whole.dll").c_str(), FILE_ATTRIBUTE_READONLY);
        putFile(t.root + L"\\" + folder + L"\\small.dll", "whole now");
        putFile(t.root + L"\\" + folder + L"\\both.dll", "DCS\x01newer");
        putFile(t.root + L"\\" + folder + L"\\new.dll", "new");
        putFile(t.root + L"\\" + manifest, "DCM\x01small");
        putFile(t.root + L"\\" + settings, "newer");
    };
    Small first(L"clean_put_back_merges");
    auto expected = all(first.root);
    expected[folder + L"\\b.dll"] = "b";
    expected[folder + L"\\sub\\b.dll"] = "sub b";
    expected[folder + L"\\deep\\er\\c.dll"] = "c";
    expected[folder + L"\\whole.dll"] = "whole";
    expected[folder + L"\\sub\\a.dll"] = "newer";
    expected[folder + L"\\small.dll"] = "whole now";
    expected[folder + L"\\both.dll"] = "DCS\x01newer";
    expected[folder + L"\\new.dll"] = "new";
    expected[settings] = "newer";                         // and the manifest is the whole one of before
    size_t steps = 1;
    for (size_t stop = 0; stop <= steps; stop++) {
        Small t(L"clean_put_back_merges");
        prepare(t);
        fs::remove(t.root + L"\\_removed\\plan.txt");
        size_t at = 0;
        {
            Fault f([&](const std::wstring&) { if (at++ == stop) throw Stopped(); });
            try { t.finish(); } catch (const Stopped&) {}
        }
        steps = std::max(steps, at);
        CHECK(message([&] { t.finish(); }) == "(no Error)");
        CHECK(all(t.root) == expected && !fs::exists(t.root + L"\\_removed"));
    }
    CHECK(steps > 8);
    // It came back, was moved away by the resumed plan, and only then the plan turned out to be out of date
    Small t(L"clean_put_back_merges");
    prepare(t);
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-moved") throw Stopped(); });
        CHECK_THROWS_AS(t.finish(), Stopped);
    }
    CHECK(!fs::exists(t.root + L"\\" + folder));
    History(t.root).add(row(L"26300.7000", L"Enterprise"), {});
    t.finish();
    auto now = all(t.root);
    for (auto& [path, content] : expected) if (path.starts_with(L"WinSxS")) CHECK(now[path] == content);
}

TEST(clean_put_back_mismatch) {                           // a link, or a file where the other copy has a folder: named, and never deleted
    auto outside = freshDir(L"clean_mismatch_outside");
    putFile(outside + L"\\precious.txt", "x");
    Small whole(L"clean_mismatch_whole");
    auto original = all(whole.root);
    const auto folder = L"WinSxS\\" + comp(L"a", 8000);
    auto link = [&](const std::wstring& at) { CHECK(_wsystem((L"mklink /J \"" + at + L"\" \"" + outside + L"\" >nul").c_str()) == 0); };
    struct { std::wstring at; bool isLink; } obstacles[] = {{folder, false}, {folder, true}, {folder + L"\\sub", false}, {folder + L"\\sub", true}, {L"WinSxS\\Manifests\\" + comp(L"a", 8000) + L".manifest", true}};
    for (auto& o : obstacles)
        for (bool undo : {true, false}) {                 // put back, or carried out with a copy that came back
            Small t(L"clean_put_back_mismatch");
            {
                Fault f([&](const std::wstring& n) { if (n == L"clean-moved") throw Stopped(); });
                CHECK_THROWS_AS(t.keep(), Stopped);
            }
            if (undo) fs::remove(t.root + L"\\_removed\\plan.txt");
            auto at = t.root + L"\\" + o.at;
            fs::create_directories(fs::path(at).parent_path());
            if (o.isLink) link(at); else putFile(at, "not a folder");
            CHECK(has(message([&] { t.finish(); }), utf8(o.at).c_str()));
            auto files = all(t.root);                     // the folder may be back already when the manifest is the problem
            CHECK(files.contains(L"_removed\\" + comp(L"a", 8000) + L"\\sub\\a.dll") || files.contains(folder + L"\\sub\\a.dll"));
            CHECK(files.contains(L"_removed\\Manifests\\" + comp(L"a", 8000) + L".manifest") && fs::exists(outside + L"\\precious.txt"));
            CHECK(_wsystem(((o.isLink ? L"rmdir \"" : L"del \"") + at + L"\"").c_str()) == 0);
            if (!undo) continue;
            CHECK(message([&] { t.finish(); }) == "(no Error)");
            CHECK(all(t.root) == original && !fs::exists(t.root + L"\\_removed"));
        }
}

TEST(clean_rest_in_use) {                                 // what is said when only rubbish cannot be deleted must be true
    auto hold = [](const std::wstring& file) { return CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); };
    const auto file = L"\\_removed\\" + comp(L"a", 8000) + L"\\sub\\a.dll";
    Small done(L"clean_rest_done");
    HANDLE held = nullptr;
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-done") held = hold(done.root + file); });
        CHECK(has(message([&] { done.keep(); }), "The clean-up itself is done."));
    }
    CloseHandle(held);
    Small undone(L"clean_rest_undone");
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-moved") throw Stopped(); });
        CHECK_THROWS_AS(undone.keep(), Stopped);
    }
    fs::remove(undone.root + L"\\_removed\\plan.txt");
    putFile(undone.root + L"\\_removed\\other.txt", "x");
    held = hold(undone.root + L"\\_removed\\other.txt");
    auto text = message([&] { undone.finish(); });
    CloseHandle(held);
    CHECK(has(text, "is back in WinSxS") && text.find("is done") == text.npos);
    CHECK(fs::exists(undone.root + L"\\WinSxS\\" + comp(L"a", 8000) + L"\\sub\\a.dll"));
}

TEST(clean_opening) {                                     // opening the folder ends what an earlier run left, before anything else can be done
    Small whole(L"clean_opening_whole");
    auto original = all(whole.root);
    whole.keep();
    auto expected = all(whole.root);
    auto open = [](Small& t) { RepairSource s(t.root, t.p); return std::pair(s.problem, s.undone); };
    const std::pair<std::string, bool> fine{"", false}, undone{"", true};
    CHECK(open(whole) == fine);
    for (auto name : {L"clean-planned", L"clean-moving", L"clean-moved", L"clean-history", L"clean-done", L"clean-deleting"}) {
        Small t(L"clean_opening");
        {
            Fault f([&](const std::wstring& n) { if (n == name) throw Stopped(); });
            CHECK_THROWS_AS(t.keep(), Stopped);
        }
        CHECK(open(t) == fine && all(t.root) == expected && !fs::exists(t.root + L"\\_removed"));
    }
    // A damaged plan: the folder opens, and nothing can be changed
    Small t(L"clean_opening");
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-moved") throw Stopped(); });
        CHECK_THROWS_AS(t.keep(), Stopped);
    }
    putFile(t.root + L"\\_removed\\plan.txt", "damaged");
    auto before = filesUnder(t.root);
    std::wstring warned;
    t.p.warn = [&](const std::wstring& m) { warned += m; };
    {
        RepairSource s(t.root, t.p);
        CHECK(has(s.problem, "_removed\\plan.txt") && has(s.problem, "Move only that file somewhere else") && wide(s.problem) == warned);
        CHECK(s.history().rows().size() == 4);
        CleanPlan plan;
        CHECK(message([&] { loadFiles({L"C:\\x.wim"}, s, t.p); }) == s.problem);
        CHECK(message([&] { indexSource(s, t.p); }) == s.problem);
        CHECK(message([&] { applyKeep(s, plan, {7000}, t.p); }) == s.problem);
    }
    CHECK(filesUnder(t.root) == before);
    fs::remove(t.root + L"\\_removed\\plan.txt");       // as the text says
    CHECK(open(t) == undone && all(t.root) == original && open(t) == fine);
}

TEST(clean_plan_too_old) {                                // loaded between showing the plan and carrying it out
    Since t(L"clean_plan_too_old");
    RepairSource s(t.root, t.p);
    auto plan = planKeep(indexSource(s, t.p), s.history(), s.family(), {7000});
    t.load(L"26300.7000", L"Enterprise", {comp(L"ent", 7000)});
    auto before = all(t.root + L"\\WinSxS");
    CHECK(has(message([&] { applyKeep(s, plan, {7000}, t.p); }), "26300.7000"));
    CHECK(all(t.root + L"\\WinSxS") == before && editions(t.root).size() == 5 && !fs::exists(t.root + L"\\_removed"));
}

TEST(clean_new_ticks) {                                   // a build added after an interruption must not be lost quietly
    Small t(L"clean_new_ticks");
    {
        Fault f([&](const std::wstring& n) { if (n == L"clean-moving") throw Stopped(); });
        CHECK_THROWS_AS(t.keep(), Stopped);
    }
    std::wstring log;
    t.p.log = [&](const std::wstring& m) { log += m + L"\n"; };
    auto before = all(t.root);
    History h(t.root);
    auto text = message([&] { finishKeep(t.root, h, t.p, {7000, 8000}); });
    CHECK(has(text, "8000") && has(text, "7000"));
    CHECK(all(t.root) == before);
    CHECK(message([&] { finishKeep(t.root, h, t.p, {7000}); }) == "(no Error)");
    CHECK(log.find(L"keeps 7000") != log.npos && editions(t.root).size() == 3 && !fs::exists(t.root + L"\\_removed"));
}

TEST(clean_flushed) {                                     // the plan before anything moves, builds.csv before the plan is done with
    Small t(L"clean_flushed");
    Names points;
    Fault f([&](const std::wstring& n) { if (points.empty() || points.back() != n) points.push_back(n); });
    t.keep();
    CHECK(points == (Names{L"flushed", L"clean-planned", L"clean-moving", L"clean-moved", L"flushed", L"clean-history", L"clean-done", L"clean-deleting"}));
}

TEST(clean_in_use) {
    Small t(L"clean_in_use");
    auto open = [&] { return CreateFileW((t.root + L"\\WinSxS\\" + comp(L"a", 8000) + L"\\sub\\a.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); };
    HANDLE held = open();
    CHECK(held != INVALID_HANDLE_VALUE);
    auto text = message([&] { t.keep(); });
    CHECK(has(text, utf8(comp(L"a", 8000)).c_str()) && has(text, "Open this folder again"));
    CHECK(fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 7000)) && editions(t.root).size() == 4);
    CloseHandle(held);
    t.finish();
    CHECK(!fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)) && editions(t.root).size() == 3 && !fs::exists(t.root + L"\\_removed"));
    // Let go after a moment: no error at all
    Small u(L"clean_in_use");
    held = open();
    std::thread later([&] { std::this_thread::sleep_for(300ms); CloseHandle(held); });
    CHECK(message([&] { u.keep(); }) == "(no Error)");
    later.join();
}

TEST(clean_links) {                                       // what a link in a removed component points to stays
    Small t(L"clean_links");
    auto outside = freshDir(L"clean_outside");
    putFile(outside + L"\\precious.txt", "x");
    auto folder = t.root + L"\\WinSxS\\" + comp(L"a", 8000);
    auto link = [&](const std::wstring& at) { return _wsystem((L"mklink /J \"" + at + L"\" \"" + outside + L"\" >nul").c_str()) == 0; };
    CHECK(link(folder + L"\\link"));
    SetFileAttributesW((folder + L"\\sub\\a.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    t.keep();
    CHECK(!fs::exists(folder) && !fs::exists(t.root + L"\\_removed") && fs::exists(outside + L"\\precious.txt"));
    CHECK(link(t.root + L"\\_removed"));                  // _removed itself is one
    t.finish();
    CHECK(GetFileAttributesW((t.root + L"\\_removed").c_str()) == INVALID_FILE_ATTRIBUTES && fs::exists(outside + L"\\precious.txt"));
}

TEST(clean_cancel) {
    Small t(L"clean_cancel");
    auto before = all(t.root);
    {
        RepairSource s(t.root, t.p);
        auto plan = planKeep(indexSource(s, t.p), s.history(), s.family(), {7000});
        t.p.cancel = true;
        CHECK_THROWS_AS(applyKeep(s, plan, {7000}, t.p), Cancelled);
        CHECK_THROWS(applyKeep(s, plan, {}, t.p));
    }
    CHECK(all(t.root) == before && !fs::exists(t.root + L"\\_removed"));
    // After the first move it is too late: the clean-up goes on to the end
    t.p.cancel = false;
    Fault f([&](const std::wstring& n) { if (n == L"clean-moving") t.p.cancel = true; });
    CHECK_NOTHROW(t.keep());
    CHECK(!fs::exists(t.root + L"\\WinSxS\\" + comp(L"a", 8000)) && !fs::exists(t.root + L"\\_removed"));
}
