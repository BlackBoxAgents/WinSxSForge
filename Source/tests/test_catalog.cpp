#include "test.h"
#include <windows.h>
#include "catalog.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include "util.h"

using namespace forge;

static std::string fixture(const char* name) {
    std::wstring path = wide(FIXTURE_DIR) + L"\\" + wide(name);
    std::ranges::replace(path, L'/', L'\\');   // \\?\ paths do not accept /
    auto d = readFile(path);
    return std::string(d.begin(), d.end());
}

TEST(catalog_search) {
    auto e = parseSearch(fixture("search-25H2-2026-12.html"));
    CHECK(e.size() == 5);
    CHECK(e[1].kb == L"KB5143579" && e[1].date == "2026-12-10" && e[1].size == 5339966907 && e[1].ubr == 10251);
    CHECK(std::ranges::count_if(e, isWanted) == 4);        // not the Safe OS one
    CHECK(e[3].dotnet && !e[3].preview);
    CHECK(parseSearch(fixture("search-none.html")).empty());
    CHECK_THROWS_AS(parseSearch("<html>something else</html>"), CatalogUnreadable);   // page changed: must not look like "no patches"
}

TEST(catalog_filter) {
    for (auto& x : parseSearch(fixture("search-26H2.html"))) {
        if (x.title.find(L"Dynamic Update") != x.title.npos || x.title.find(L"arm64") != x.title.npos) CHECK(!isWanted(x));
        CHECK(x.preview == (x.title.find(L"Preview") != x.title.npos));
    }
}

TEST(catalog_dialog) {
    auto f = parseDownloadDialog(fixture("dialog-KB5143579.html"));
    CHECK(f.size() == 2);
    auto& k = *std::ranges::find_if(f, [](auto& x) { return x.name.starts_with(L"windows11.0-kb5143579-x64"); });
    CHECK(k.sha256 == "12637B67905A4D601A280F931A21D959228A4666AD6753BEEECAB12F93FFC524");
    CHECK(k.sha1.size() == 40 && k.url.starts_with(L"https://"));
    CHECK_THROWS(parseDownloadDialog("<html></html>"));
}

TEST(catalog_kb_typed) {
    Progress p;
    CHECK_THROWS(findKb(L"hello", p));          // refused before any network use
    CHECK_THROWS(findKb(L"KB12", p));
}

static std::string row(const char* title, const char* date = "12/10/2026", const char* size = "123") {
    return std::string("<tr id=\"21f05e97-4133-4f14-bfd3-38ba3aeb9759_R0\"><td id=\"x_C1_R0\"><a>") + title + "</a></td><td id=\"x_C4_R0\">" + date +
           "</td><td><span id=\"x_originalSize\">" + size + "</span></td></tr>";
}

TEST(catalog_changed_page) {
    CHECK_NOTHROW(parseSearch(row("2026-12 Cumulative Update x64 (KB5143579) (26200.10251)")));
    CHECK_THROWS(parseSearch(row("a title without a kb number")));                 // rows present, none readable
    CHECK_THROWS(parseSearch(row("x64 (KB5143579) (26200.99999999999999999999)"))); // number too big for uint32
    CHECK_THROWS(parseSearch(row("x64 (KB5143579)", "12/10/2026", "99999999999999999999999")));
    CHECK_THROWS(parseSearch(row("x64 (KB5143579)", "99999999999999999999/10/2026")));
}

// The catalog may answer in another language whatever is asked for. Its patches must not count as "no patches"
TEST(catalog_other_language) {
    CHECK_THROWS_AS(parseSearch(row("2026-12 kumulat&#237;v friss&#237;t&#233;s x64-alap&#250; Windows 11, version 25H2 rendszeren (KB5143579) (26200.10251)")), CatalogUnreadable);
    CHECK_THROWS_AS(parseSearch(row("2026-12 Kumulatives Update f&#252;r Windows 11, version 25H2 f&#252;r x64-basierte Systeme (KB5143579)")), CatalogUnreadable);
}

TEST(catalog_dialog_odd) {
    auto file = [](const char* index, const char* url) {
        std::string i = index;
        return "downloadInformation[0].files[" + i + "].url = '" + url + "';\ndownloadInformation[0].files[" + i + "].fileName = 'windows11.0-kb1-x64.msu';\n";
    };
    CHECK(parseDownloadDialog(file("0", "http://download.windowsupdate.com/a.msu")).at(0).url.starts_with(L"http://"));
    CHECK_THROWS(parseDownloadDialog(file("0", "ftp://example.com/a.msu")));
    CHECK_THROWS(parseDownloadDialog(file("99999999999999999999", "https://example.com/a.msu")));
}

TEST(catalog_proxy) {
    setProxy(L"127.0.0.1:1");                             // nobody listens there, so nothing leaves this PC
    std::string why;
    Progress p;
    try { findKb(L"KB5143579", p); } catch (const CatalogUnreadable& e) { why = e.what(); }
    setProxy(L"");
    CHECK(why.find("12029") != why.npos);                 // ERROR_WINHTTP_CANNOT_CONNECT
    CHECK(proxy().empty());
}

TEST(catalog_versions_of_an_update) {                    // of all its rows, also after those of one number are merged
    CHECK((parseSearch(fixture("search-25H2-2026-12.html"))[1].versions == std::vector<std::wstring>{L"25H2"}));
    CHECK(parseSearch(row("2026-12 Cumulative Update x64 (KB5143579) (26200.10251)")).at(0).versions.empty());
    Progress p;
    auto entry = [](const wchar_t* kb, const char* date, std::vector<std::wstring> versions) { CatalogEntry e{}; e.kb = kb; e.date = date; e.versions = versions; return e; };
    auto all = findAll(26100, "2024-07", p, [&](const std::wstring&, const std::string& month, Progress&) {
        return month == "2024-06" ? std::vector{entry(L"KB1", "2024-06-11", {L"24H2"}), entry(L"KB2", "2024-06-12", {L"24H2"})} : std::vector{entry(L"KB1", "2024-07-09", {L"25H2", L"24H2"})};
    });
    CHECK((all.size() == 2 && all[0].kb == L"KB1" && all[0].date == "2024-07-09" && all[0].versions == std::vector<std::wstring>{L"24H2", L"25H2"} && all[1].kb == L"KB2"));
}

TEST(catalog_all_months) {
    Progress p;
    std::mutex lock;
    std::multiset<std::string> asked;
    uint64_t done = 0, total = 0;
    p.step = [&](const std::wstring&, uint64_t d, uint64_t t) { done = std::max(done, d), total = t; };
    auto none = [&](const std::wstring& v, const std::string& m, Progress&) { std::lock_guard l(lock); asked.insert(utf8(v) + " " + m); CatalogEntry e{}; e.kb = wide(m); return std::vector{e}; };
    CHECK(findAll(26100, "2026-01", p, none).size() == 20);
    // Each version from the first month that has updates for it
    CHECK(asked.size() == 26 && asked.contains("24H2 2024-06") && asked.contains("24H2 2024-12") && asked.contains("24H2 2025-01") && asked.contains("24H2 2026-01") && !asked.contains("24H2 2026-02") && !asked.contains("24H2 2024-13"));
    CHECK(asked.contains("25H2 2025-08") && !asked.contains("25H2 2025-07") && asked.contains("25H2 2026-01"));
    CHECK(done == 26 && total == 26);
    asked.clear();
    CHECK(findAll(28000, "2026-03", p, none).size() == 2 && asked.size() == 2 && asked.contains("26H1 2026-02") && asked.contains("26H1 2026-03"));
    asked.clear();
    findAll(22621, "2023-11", p, none);
    CHECK(asked.size() == 18 && asked.contains("22H2 2022-09") && !asked.contains("23H2 2023-08") && asked.contains("23H2 2023-09"));
    CHECK_THROWS(findAll(19040, "2026-01", p, none));     // not a family that is known
    CHECK_THROWS(findAll(26100, "January", p, none));
}

TEST(catalog_of_one_windows) {                            // "22H2" is a version of Windows 10 and of Windows 11
    auto titled = [](const wchar_t* title) { CatalogEntry e{}; e.title = title; return e; };
    const auto ten = titled(L"2025-10 Cumulative Update for Windows 10 Version 22H2 for x64-based Systems (KB5066791)"), eleven = titled(L"2025-10 Cumulative Update for .NET Framework 3.5 and 4.8.1 for Windows 11, version 22H2 for x64 (KB5066133)");
    CHECK(isFor(ten, 19041, L"22H2") && !isFor(ten, 22621, L"22H2") && isFor(eleven, 22621, L"22H2") && !isFor(eleven, 19041, L"22H2") && !isFor(eleven, 22621, L"23H2"));
    CHECK(!isWanted(titled(L"2025-10 Dynamic Cumulative Update for Windows 10 Version 22H2 for x64-based Systems (KB5066791)")));       // another file with the same number
}

TEST(catalog_names_a_new_windows) {
    auto of = [](std::initializer_list<const wchar_t*> titles) {
        std::vector<CatalogEntry> all;
        for (auto t : titles) { CatalogEntry e{}; e.title = t; all.push_back(e); }
        return newWindows(all);
    };
    CHECK(of({L"2026-12 Cumulative Update for Windows 11, version 26H2 for x64-based Systems (KB1)", L"2026-12 Cumulative Update for Windows 11 for x64-based Systems (KB2)", L"2026-12 Cumulative Update for Windows 10 Version 1809 for x64-based Systems (KB3)",
              L"2026-12 Cumulative Update for Windows 11, version 23H2 for x64-based Systems (KB4)", L"2026-12 Cumulative Update for Microsoft server operating system version 23H2 for x64-based Systems (KB5)"}).empty());
    CHECK((of({L"2027-09 Cumulative Update for Windows 11, version 27H2 for x64-based Systems (KB1)", L"2027-09 Cumulative Update for .NET Framework 3.5 for Windows 11 Version 27H2 for x64 (KB2)", L"2027-09 Cumulative Update for Windows 12 for x64-based Systems (KB3)",
               L"2027-09 Cumulative Update for Windows 12, version 28H2 for x64-based Systems (KB4)", L"2027-09 Safe OS Dynamic Update for Windows 13 for x64-based Systems (KB5)"}) == std::vector<std::wstring>{L"Windows 11 27H2", L"Windows 12", L"Windows 12 28H2"}));
}

TEST(catalog_month_that_fails) {
    Progress p;
    std::mutex lock;
    std::map<std::string, int> tries;
    auto failing = [&](int times) { return [&, times](const std::wstring&, const std::string& m, Progress&) -> std::vector<CatalogEntry> {
        { std::lock_guard l(lock); if (m == "2024-08" && ++tries[m] <= times) throw CatalogUnreadable("no"); }
        CatalogEntry e{}; e.kb = wide("KB" + m); return {e};
    }; };
    CHECK(findAll(26100, "2024-10", p, failing(4)).size() == 5);         // the catalog refuses pages for some seconds when it is asked a lot
    tries.clear();
    CHECK_THROWS_AS(findAll(26100, "2024-10", p, failing(99)), CatalogUnreadable);      // not a list without that month
    CHECK(tries["2024-08"] == 5);
    std::atomic<int> begun = 0;
    auto waits = [&](const std::wstring&, const std::string&, Progress& mine) -> std::vector<CatalogEntry> {
        begun++; p.cancel = true;
        while (!mine.cancel) Sleep(1);                    // it reaches those that work
        throw Cancelled{};
    };
    CHECK_THROWS_AS(findAll(26100, "2026-12", p, waits), Cancelled);
    CHECK(begun <= 12);
}

// An empty answer is how the catalog looks in an outage, but a month can also really have nothing: it is asked for again, and then named
TEST(catalog_month_that_is_empty) {
    Progress p;
    std::mutex lock;
    std::map<std::string, int> tries;
    std::vector<CatalogMonth> odd;
    auto empty = [&](std::string from, std::string to, int times) { return [&, from, to, times](const std::wstring& v, const std::string& m, Progress&) -> std::vector<CatalogEntry> {
        { std::lock_guard l(lock); if (m >= from && m <= to && ++tries[utf8(v) + " " + m] <= times) return {}; }
        CatalogEntry e{}; e.kb = wide("KB" + m); return {e};
    }; };
    auto find = [&](uint32_t family, const char* until, const char* from, const char* to, int times) { tries.clear(), odd.clear(); return findAll(family, until, p, empty(from, to, times), &odd).size(); };
    using Months = std::vector<CatalogMonth>;
    CHECK(find(26100, "2024-10", "2024-08", "2024-08", 2) == 5 && tries["24H2 2024-08"] == 3 && odd.empty());
    CHECK(find(26100, "2024-10", "2024-08", "2024-08", 99) == 4 && tries["24H2 2024-08"] == 5);
    CHECK((odd == Months{{L"24H2", "2024-08"}}));
    // The month that has begun. In December 2026 the second Tuesday is the 8th
    CHECK(find(28000, "2026-12-23", "2026-12", "2026-12", 2) == 11 && tries["26H1 2026-12"] == 3 && odd.empty());
    CHECK(find(28000, "2026-12-09", "2026-12", "2026-12", 99) == 10 && tries["26H1 2026-12"] == 5);
    CHECK((odd == Months{{L"26H1", "2026-12"}}));
    CHECK(find(28000, "2026-12-08", "2026-12", "2026-12", 99) == 10 && tries["26H1 2026-12"] == 5 && odd.empty());
    find(28000, "2026-12-01", "2026-11", "2026-12", 99);
    CHECK((odd == Months{{L"26H1", "2026-11"}}));
    // All of a version, and nothing from before its first month
    CHECK(find(28000, "2026-03-31", "2024-01", "2026-12", 99) == 0);
    CHECK((odd == Months{{L"26H1", "2026-02"}, {L"26H1", "2026-03"}}));
    // Three years after its first month a version may have no updates any more. A gap before a later update is still odd
    find(28000, "2029-04", "2029-02", "2029-12", 99);
    CHECK(odd.empty());
    find(28000, "2029-04", "2029-01", "2029-12", 99);
    CHECK((odd == Months{{L"26H1", "2029-01"}}));
    find(28000, "2029-04", "2029-03", "2029-03", 99);
    CHECK((odd == Months{{L"26H1", "2029-03"}}));
    CHECK_THROWS(findAll(28000, "2026-12-99", p, empty("", "", 0)));
}

TEST(catalog_pages) {
    auto page = [](const char* of, const char* kb) { return std::string("<span id=\"ctl00_catalogBody_searchDuration\">26 - 50 of 51 (page ") + of + ")</span>" + row((std::string("2026-12 Cumulative Update x64 (") + kb + ") (26200.10251)").c_str()); };
    std::vector<size_t> asked;
    auto all = searchPages([&](size_t n) { asked.push_back(n); return page(n ? n == 1 ? "2 of 3" : "3 of 3" : "1 of 3", n ? n == 1 ? "KB5000002" : "KB5000003" : "KB5000001"); });
    CHECK(all.size() == 3 && all[2].kb == L"KB5000003" && asked.size() == 3 && asked[2] == 2);
    CHECK(searchPages([&](size_t) { return fixture("search-25H2-2026-12.html"); }).size() == 5);
    CHECK_THROWS_AS(searchPages([&](size_t n) { return n ? fixture("search-none.html") : page("1 of 3", "KB5000001"); }), CatalogUnreadable);       // cut
    CHECK_THROWS_AS(searchPages([&](size_t) { return page("1 of 99999999999999999999", "KB5000001"); }), CatalogUnreadable);
    CHECK_THROWS_AS(searchPages([&](size_t) { return page("1 of 3", "KB5000001"); }), CatalogUnreadable);                // the first one again and again
    auto other = [&](const char* of) { return "<span id=\"ctl00_catalogBody_searchDuration\">26 - 50 of 51 (page " + std::string(of) + ")</span>" + row("Windows Malicious Software Removal Tool x64 (KB890830)"); };
    CHECK(searchPages([&](size_t n) { return n ? other("2 of 2") : page("1 of 2", "KB5000001"); }).size() == 2);         // the last rows need not be updates of Windows
    CHECK_THROWS_AS(searchPages([&](size_t n) { return other(n ? "2 of 2" : "1 of 2"); }), CatalogUnreadable);
}
