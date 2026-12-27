#include "test.h"
#include <windows.h>
#include "catalog.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include "components.h"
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

// An update as the catalog has it, and a page with such ones
static CatalogEntry upd(const std::string& month, const wchar_t* version, const std::wstring& kb, const wchar_t* windows = L"Windows 11") {
    CatalogEntry e{};
    e.title = wide(month) + L" Cumulative Update for " + windows + L", version " + version + L" for x64-based Systems (" + kb + L")", e.kb = kb, e.date = month + "-10", e.versions = {version};
    return e;
}
static CatalogPage pageWith(std::vector<CatalogEntry> rows, uint32_t number = 1, uint32_t pages = 1, const char* all = "") { return {std::move(rows), number, pages, all}; }
static std::vector<std::string> monthsFrom(int year, int month, const std::string& last) {
    std::vector<std::string> all;
    for (char text[16]; snprintf(text, sizeof text, "%04d-%02d", year, month), text <= last; month == 12 ? year++, month = 1 : month++) all.push_back(text);
    return all;
}

TEST(catalog_versions_of_an_update) {                    // of all its rows, also after those of one number are merged
    CHECK((parseSearch(fixture("search-25H2-2026-12.html"))[1].versions == std::vector<std::wstring>{L"25H2"}));
    CHECK(parseSearch(row("2026-12 Cumulative Update x64 (KB5143579) (26200.10251)")).at(0).versions.empty());
    using V = std::vector<std::wstring>;
    CHECK(parseSearch(row("2021-06 Cumulative Update for Windows 10 Version 2004 for x64-based Systems (KB5004476)")).at(0).versions == V{L"2004"});
    CHECK(parseSearch(row("2023-05 Cumulative Update for Windows 10, version 20H2 for x64-based Systems (KB5020044)")).at(0).versions == V{L"20H2"});          // not the digits in the number
    CHECK((parseSearch(row("2021-05 Cumulative Update for Windows 10 Version 2004, Windows 10 Version 20H2 and Windows 10 Version 21H1 for x64 (KB5003173)")).at(0).versions == V{L"2004", L"20H2", L"21H1"}));
    Progress p;
    auto all = findAll(26100, "2025-09", p, [&](const std::wstring& v, uint32_t, Progress&) {
        return pageWith(v == L"24H2" ? std::vector{upd("2025-09", L"24H2", L"KB1"), upd("2025-08", L"24H2", L"KB2")} : v == L"25H2" ? std::vector{upd("2025-09", L"25H2", L"KB1")} : std::vector{upd("2025-09", L"26H2", L"KB3")});
    });
    CHECK((all.size() == 3 && all[0].kb == L"KB3" && all[1].kb == L"KB1" && all[1].versions == V{L"24H2", L"25H2"} && all[2].kb == L"KB2"));
}

TEST(catalog_all_pages) {
    Progress p;
    std::mutex lock;
    std::multiset<std::string> asked;
    uint64_t done = 0, total = 0;
    int now = 0, most = 0;
    p.step = [&](const std::wstring&, uint64_t d, uint64_t t) { done = d, total = t; };
    auto three = [&](const std::wstring& v, uint32_t n, Progress&) {
        { std::lock_guard l(lock); asked.insert(utf8(v) + " " + std::to_string(n)), most = std::max(most, ++now); }
        Sleep(5);
        std::lock_guard l(lock);
        now--;
        return pageWith({upd("2025-0" + std::to_string(n), v.c_str(), L"KB" + v.substr(0, 2) + std::to_wstring(n)), upd("2025-01", L"99H9", L"KB99")}, n, 3, "6");
    };
    CHECK(findAll(26100, "2025-03", p, three).size() == 9);                    // without the one for another version
    CHECK(asked.size() == 9 && asked.count("24H2 1") == 1 && asked.count("25H2 3") == 1 && asked.count("26H2 2") == 1);
    CHECK(done == 9 && total == 9 && most <= 3);
    CHECK_THROWS(findAll(19040, "2026-01", p, three));    // not a family that is known
    for (auto bad : {"January", "2026-12-99"}) CHECK_THROWS(findAll(26100, bad, p, three));
    CHECK(findAll(26100, "2001-01-01", p, three).size() == 9);                 // the date of the PC says nothing about what there is
}

TEST(catalog_of_one_windows) {                            // "22H2" is a version of Windows 10 and of Windows 11
    auto titled = [](const char* title) { return parseSearch(row(title)).at(0); };
    const auto ten = titled("2025-10 Cumulative Update for Windows 10 Version 22H2 for x64-based Systems (KB5066791)"), eleven = titled("2025-10 Cumulative Update for .NET Framework 3.5 and 4.8.1 for Windows 11, version 22H2 for x64 (KB5066133)");
    CHECK(isFor(ten, 19041) && !isFor(ten, 22621) && isFor(eleven, 22621) && !isFor(eleven, 19041) && !isFor(eleven, 26100));
    CHECK(!isWanted(titled("2025-10 Dynamic Cumulative Update for Windows 10 Version 22H2 for x64-based Systems (KB5066791)")));       // another file with the same number
    CHECK(!isFor(titled("2022-10 Cumulative Update Preview for Windows Server, version 20H2 for x64-based Systems (KB5018482)"), 19041) && !isFor(titled("2021-06 Cumulative Update for Windows 10 Version 1909 for x64-based Systems (KB5020044)"), 19041));
}
TEST(catalog_page_of_windows_10) {                        // real ones of 2026-12-26
    const auto one = parsePage(fixture("search-win10-2004-1.html")), three = parsePage(fixture("search-win10-2004-3.html"));
    CHECK(one.rows.size() == 25 && one.number == 1 && one.pages == 3 && one.all == "59" && three.rows.size() == 9 && three.number == 3 && three.all == "59");
    CHECK(one.rows[1].kb == L"KB5008212" && one.rows[1].date == "2021-12-14" && one.rows[1].versions == std::vector<std::wstring>{L"2004"} && monthOf(one.rows[1]) == "2021-12");
    CHECK(std::ranges::count_if(one.rows, isWanted) == 23 && std::ranges::count_if(one.rows, [](auto& e) { return isFor(e, 19041); }) == 22);      // two are Dynamic, three for Windows Server
}
TEST(catalog_that_asks_to_wait) {
    const char* busy = "<html><span id=\"ctl00_catalogBody_searchThrottled\">Too many search requests. Please wait a few minutes and try again.</span></html>";
    CHECK_THROWS_AS(parsePage(busy), CatalogBusy);
    CHECK_THROWS_AS(parseSearch(busy), CatalogBusy);
    CHECK_THROWS_AS(parseDownloadDialog(busy), CatalogBusy);
    // All stop at once, nothing is asked twice, and the next search asks only for the rest
    Progress p;
    std::mutex lock;
    std::multiset<std::string> asked;
    bool wait = true;
    CatalogKept kept;
    auto search = [&](const std::wstring& v, uint32_t n, Progress&) {
        std::lock_guard l(lock);
        asked.insert(utf8(v) + " " + std::to_string(n));
        if (wait && asked.size() > 6) throw CatalogBusy("wait");
        return pageWith({upd("2022-10", v.c_str(), L"KB" + v.substr(0, 2) + std::to_wstring(n), L"Windows 10")}, n, 9, "209");
    };
    CHECK_THROWS_AS(findAll(19041, "2022-10", p, search, nullptr, &kept), CatalogBusy);
    CHECK(asked.size() >= 7 && asked.size() <= 9 && kept.size() == 6);
    wait = false;
    CHECK(!findAll(19041, "2022-10", p, search, nullptr, &kept).empty() && kept.empty());
    CHECK(asked.size() <= 45 + 3 && asked.size() >= 45 + 1);
}
TEST(catalog_that_changes_while_it_is_read) {             // the rows move from page to page then
    Progress p;
    std::mutex lock;
    int asked = 0;
    auto search = [&](const std::wstring&, uint32_t n, Progress&) {
        std::lock_guard l(lock);
        const bool after = ++asked > 2;                   // a new update came: page 2 begins with the last one of page 1
        const std::vector<const wchar_t*> kbs = after ? std::vector{L"KB9", L"KB1", L"KB2", L"KB3", L"KB4"} : std::vector{L"KB1", L"KB2", L"KB3", L"KB4"};
        std::vector<CatalogEntry> rows;
        for (size_t i = (n - 1) * 2; i < std::min<size_t>(n * 2, kbs.size()); i++) rows.push_back(upd("2026-03", L"26H1", kbs[i]));
        return pageWith(rows, n, after ? 3 : 2, after ? "5" : "4");
    };
    CHECK(findAll(28000, "2026-03", p, search).size() == (asked > 2 ? 5 : 4));
    asked = 1;
    CHECK(findAll(28000, "2026-03", p, search).size() == 5);
    int count = 0;
    CHECK_THROWS_AS(findAll(28000, "2026-03", p, [&](const std::wstring&, uint32_t n, Progress&) { std::lock_guard l(lock); return pageWith({upd("2026-03", L"26H1", L"KB1")}, n, 2, std::to_string(++count).c_str()); }), CatalogUnreadable);      // again and again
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

TEST(catalog_page_that_fails) {
    Progress p;
    std::mutex lock;
    std::map<std::string, int> tries;
    auto failing = [&](int times) { return [&, times](const std::wstring& v, uint32_t n, Progress&) {
        { std::lock_guard l(lock); if (v == L"25H2" && n == 2 && ++tries["25H2 2"] <= times) throw CatalogUnreadable("no"); }
        return pageWith({upd("2025-0" + std::to_string(n), v.c_str(), L"KB" + v.substr(0, 2) + std::to_wstring(n))}, n, 2, "2");
    }; };
    CHECK(findAll(26100, "2024-10", p, failing(4)).size() == 6);         // the catalog refuses pages for some seconds when it is asked a lot
    tries.clear();
    CHECK_THROWS_AS(findAll(26100, "2024-10", p, failing(99)), CatalogUnreadable);      // not a list without that page
    CHECK(tries["25H2 2"] == 5);
    CHECK_THROWS_AS(findAll(26100, "2024-10", p, [](const std::wstring& v, uint32_t, Progress&) { return pageWith({upd("2025-01", v.c_str(), L"KB1")}, 1, 2, "2"); }), CatalogUnreadable);       // the first one again
    // One in another language
    CHECK_THROWS_AS(findAll(28000, "2026-03", p, [](const std::wstring&, uint32_t, Progress&) { CatalogEntry e{}; e.title = L"2026-03 Kumulatives Update", e.kb = L"KB1"; return pageWith({e}); }), CatalogUnreadable);
    auto last = [](const wchar_t* title) { return [title](const std::wstring& v, uint32_t n, Progress&) {
        CatalogEntry other{};
        other.title = title, other.kb = L"KB7";
        return pageWith({n == 1 ? upd("2026-03", v.c_str(), L"KB1") : other}, n, 2, "26");
    }; };
    for (auto t : {L"2026-03 Kumulatives Update f\u00fcr Windows 11", L"2026-03 Kumulativ oppdatering for Windows 11"}) CHECK_THROWS_AS(findAll(28000, "2026-03", p, last(t)), CatalogUnreadable);       // not without the updates of that page
    for (auto t : {L"2026-03 Safe OS Dynamic Update for Windows 11, version 26H1 for x64-based Systems (KB7)", L"2026-03 Security Update for Windows Server"}) CHECK(findAll(28000, "2026-03", p, last(t)).size() == 1);
    // It never gives more than 1000 rows, and does not say that there are more
    const std::string full = "<span id=\"ctl00_catalogBody_searchDuration\">1 - 25 of 1000 (page 1 of 40)</span>" + row("2026-03 Cumulative Update for Windows 11, version 26H1 for x64-based Systems (KB5000001)");
    CHECK_THROWS_AS(parsePage(full), CatalogUnreadable);
    CHECK(parsePage(full.substr(full.find("</span>"))).rows.size() == 1);        // a page without a count
    CHECK(parsePage(std::string(full).replace(full.find("1000"), 4, "999")).pages == 40);
    std::atomic<int> begun = 0;
    auto waits = [&](const std::wstring&, uint32_t, Progress& mine) -> CatalogPage {
        begun++; p.cancel = true;
        while (!mine.cancel) Sleep(1);                    // it reaches those that work
        throw Cancelled{};
    };
    CHECK_THROWS_AS(findAll(26100, "2026-12", p, waits), Cancelled);
    CHECK(begun <= 3);
}

// Microsoft takes updates back, so a month can have nothing. An empty search is how the catalog looks in an outage: it is asked again, and then named
TEST(catalog_month_that_is_empty) {
    Progress p;
    std::vector<CatalogMonth> odd;
    using Months = std::vector<CatalogMonth>;
    // All months of 26H1 from its first one, but not those
    auto find = [&](const char* until, const std::string& last, const std::string& from = "9", const std::string& to = "0") {
        odd.clear();
        return findAll(28000, until, p, [&](const std::wstring&, uint32_t, Progress&) {
            std::vector<CatalogEntry> rows;
            for (auto& m : monthsFrom(2026, 2, last)) if (m < from || m > to) rows.push_back(upd(m, L"26H1", L"KB" + wide(m)));
            return pageWith(rows);
        }, &odd).size();
    };
    CHECK(find("2026-12-26", "2026-12") == 11 && odd.empty());
    CHECK((find("2026-12-26", "2026-12", "2026-08", "2026-08") == 10 && odd == Months{{L"26H1", "2026-08", true}}));
    // The month that has begun. In December 2026 the second Tuesday is the 8th
    CHECK((find("2026-12-09", "2026-11") == 10 && odd == Months{{L"26H1", "2026-12"}}));
    CHECK(find("2026-12-08", "2026-11") == 10 && odd.empty());
    CHECK((find("2026-12-01", "2026-10") == 9 && odd == Months{{L"26H1", "2026-11"}}));
    // Three years after its first month a version may have no updates any more. A gap before a later update is still named
    CHECK(find("2029-04", "2029-01") == 36 && odd.empty());
    CHECK((find("2029-04", "2028-12") == 35 && odd == Months{{L"26H1", "2029-01"}}));
    CHECK((find("2029-04", "2029-04", "2029-03", "2029-03") == 38 && odd == Months{{L"26H1", "2029-03", true}}));
    CHECK(find("2001-01-01", "2026-12") == 11 && odd.empty());
    // Nothing at all: asked for five times
    std::atomic<int> tries = 0;
    odd.clear();
    CHECK((findAll(28000, "2026-12", p, [&](const std::wstring&, uint32_t, Progress&) { tries++; return CatalogPage{}; }, &odd).empty() && tries == 5 && odd == Months{{L"26H1", ""}}));
    // The versions of Windows 10 have the same updates: a month is there if one of them has it
    odd.clear();
    findAll(19041, "2022-12", p, [&](const std::wstring& v, uint32_t, Progress&) {
        std::vector<CatalogEntry> rows;
        for (auto& m : monthsFrom(2020, 5, "2022-12")) if (v == L"22H2" ? m >= "2022-10" && m != "2022-11" : v == L"21H2" ? m == "2022-11" || m == "2021-12" : v == L"2004" && m < "2022-10" && m != "2021-12" && m != "2021-08") rows.push_back(upd(m, v.c_str(), L"KB" + wide(m), L"Windows 10"));
        return pageWith(rows);
    }, &odd);
    CHECK((odd == Months{{L"20H2", ""}, {L"21H1", ""}, {L"22H2", "2021-08", true}}));
    // Those of Windows 11 not
    odd.clear();
    findAll(22621, "2023-10", p, [&](const std::wstring& v, uint32_t, Progress&) {
        std::vector<CatalogEntry> rows;
        for (auto& m : v == L"22H2" ? monthsFrom(2022, 9, "2023-10") : monthsFrom(2023, 10, "2023-10")) rows.push_back(upd(m, v.c_str(), L"KB" + wide(m)));
        return pageWith(rows);
    }, &odd);
    CHECK((odd == Months{{L"23H2", "2023-09", true}}));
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
