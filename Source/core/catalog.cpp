#include "catalog.h"
#include "components.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <regex>
#include <thread>

namespace forge {

namespace {

const char* kNoRead = "The Microsoft Update Catalog could not be read. You can still add .msu or .cab files by hand.";

std::string decodeEntities(std::string s) {
    static const std::pair<const char*, const char*> table[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&amp;", "&"}};
    for (auto& [from, to] : table)
        for (size_t at = 0; (at = s.find(from, at)) != s.npos; at += strlen(to)) s.replace(at, strlen(from), to);
    return s;
}

std::string trim(std::string s) {
    auto space = [](unsigned char c) { return isspace(c); };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), space));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), space).base(), s.end());
    return s;
}

// Text of the cell whose id contains `marker` (e.g. "_C1_"), tags removed
std::string cellText(std::string_view row, std::string_view marker) {
    size_t at = row.find(marker);
    if (at == row.npos) return {};
    at = row.find('>', at);
    size_t end = row.find("</td>", at);
    if (at == row.npos || end == row.npos) return {};
    std::string text;
    for (bool tag = false; char c : row.substr(at + 1, end - at - 1)) {
        if (c == '<') tag = true; else if (c == '>') tag = false; else if (!tag) text += c;
    }
    return decodeEntities(trim(text));
}

// Page-supplied digits: too big or malformed means the page is not what we know
template <class T> T number(std::string_view s) {
    T v{};
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (s.empty() || r.ec != std::errc{} || r.ptr != s.data() + s.size()) throw CatalogUnreadable(kNoRead);
    return v;
}

std::wstring lower(std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }

bool contains(const std::wstring& s, const wchar_t* part) { return s.find(part) != s.npos; }

std::mutex gProxyLock;
std::wstring gProxy;                                      // set by the window while a worker may read it

std::string http(const wchar_t* verb, const std::wstring& path, const std::string& body, Progress& progress) {
    struct Closer { void operator()(void* h) const { WinHttpCloseHandle(h); } };
    using Handle = std::unique_ptr<void, Closer>;
    const std::wstring by = proxy();
    Handle session(WinHttpOpen(L"WinSxSForge/1.0", by.empty() ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY, by.empty() ? nullptr : by.c_str(), nullptr, 0));
    if (!session) throw CatalogUnreadable(kNoRead);
    WinHttpSetTimeouts(session.get(), 60000, 60000, 60000, 60000);
    Handle connection(WinHttpConnect(session.get(), L"www.catalog.update.microsoft.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    Handle request(connection ? WinHttpOpenRequest(connection.get(), verb, path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr);
    if (!request) throw CatalogUnreadable(kNoRead);
    std::wstring headers = L"Accept-Language: en-US\r\n";
    if (!body.empty()) headers += L"Content-Type: application/x-www-form-urlencoded\r\n";
    DWORD status = 0, size = sizeof status;
    if (!WinHttpSendRequest(request.get(), headers.c_str(), (DWORD)-1, (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr) ||
        !WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) || status != 200)
        throw CatalogUnreadable(std::string(kNoRead) + " (HTTP " + std::to_string(status) + ", Windows error " + std::to_string(GetLastError()) + ")");
    std::string out;
    for (;;) {
        DWORD n = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &n)) throw CatalogUnreadable(kNoRead);                // the connection broke: not the end of the page
        if (!n) break;
        progress.check();
        size_t at = out.size();
        out.resize(at + n);
        if (!WinHttpReadData(request.get(), out.data() + at, n, &n)) throw CatalogUnreadable(kNoRead);
        out.resize(at + n);
    }
    if (out.find("</html>") == out.npos) throw CatalogUnreadable(kNoRead);     // cut off: patches would be missing without a word
    return out;
}

std::string percentEncode(std::string_view s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') out += (char)c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

std::vector<CatalogEntry> search(const std::string& query, Progress& progress) {
    progress.check();
    if (progress.log) progress.log(L"Searching the catalog for " + wide(query));
    return searchPages([&](size_t page) { return http(L"GET", L"/Search.aspx?q=" + wide(percentEncode(query)) + (page ? L"&p=" + std::to_wstring(page) : L""), {}, progress); });
}

// One entry per KB (the same patch is listed once per version), newest first
std::vector<CatalogEntry> mergeByKb(std::vector<CatalogEntry> all) {
    std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return std::tie(b.date, b.ubr, b.kb) < std::tie(a.date, a.ubr, a.kb); });
    std::vector<CatalogEntry> out;
    for (auto& e : all) {
        auto same = std::ranges::find(out, e.kb, &CatalogEntry::kb);
        if (same == out.end()) { out.push_back(std::move(e)); continue; }
        for (auto& v : e.versions) if (!std::ranges::count(same->versions, v)) same->versions.push_back(v);
    }
    for (auto& e : out) std::ranges::sort(e.versions);
    return out;
}

}

bool isWanted(const CatalogEntry& e) {
    return contains(e.title, L"x64") && contains(e.title, L"Cumulative Update") && !contains(e.title, L"Dynamic ") && !contains(e.title, L"arm64");
}

namespace {

std::vector<CatalogEntry> rowsOf(std::string_view html) {
    static const std::regex rowStart(R"(<tr id="[0-9a-fA-F-]+_R\d+")");
    static const std::regex kbRe(R"(\((KB\d+)\))"), ubrRe(R"(\(\d+\.(\d+)\)\s*$)"), dateRe(R"((\d+)/(\d+)/(\d{4}))"), versionRe(R"(version (\d\dH\d))", std::regex::icase);
    std::vector<size_t> starts;
    for (std::cregex_iterator it(html.data(), html.data() + html.size(), rowStart), end; it != end; ++it) starts.push_back(it->position());
    if (starts.empty()) {
        if (html.find("ctl00_catalogBody_noResultText") != html.npos) return {};
        throw CatalogUnreadable(kNoRead);   // not "no patches": the page is not one we know
    }
    starts.push_back(html.size());
    std::vector<CatalogEntry> out;
    for (size_t i = 0; i + 1 < starts.size(); i++) {
        std::string_view row = html.substr(starts[i], starts[i + 1] - starts[i]);
        CatalogEntry e{};
        e.id = std::string(row.substr(row.find('"') + 1, 36));
        e.title = wide(cellText(row, "_C1_"));
        std::string title = utf8(e.title), date = cellText(row, "_C4_");
        std::smatch m;
        if (std::regex_search(title, m, kbRe)) e.kb = wide(m[1].str());
        if (std::regex_search(title, m, ubrRe)) e.ubr = number<uint32_t>(m[1].str());
        if (std::regex_search(title, m, versionRe)) e.versions = {wide(m[1].str())};
        if (std::regex_match(date, m, dateRe)) {
            char buf[16];
            snprintf(buf, sizeof buf, "%s-%02u-%02u", m[3].str().c_str(), number<unsigned>(m[1].str()), number<unsigned>(m[2].str()));
            e.date = buf;
        }
        size_t at = row.find("_originalSize\">");
        if (at != row.npos) {
            std::string_view digits = row.substr(at + 15);
            e.size = number<uint64_t>(digits.substr(0, digits.find_first_not_of("0123456789")));
        }
        e.preview = contains(e.title, L"Preview");
        e.dotnet = contains(e.title, L".NET Framework");
        if (!e.kb.empty()) out.push_back(std::move(e));
    }
    if (out.empty()) throw CatalogUnreadable(kNoRead);   // rows were there but none readable: the page changed
    return out;
}

// The site may answer in another language, whatever Accept-Language asks for. Then isWanted knows no title, which must not look like "no patches"
std::vector<CatalogEntry> inEnglish(std::vector<CatalogEntry> all) {
    if (!all.empty() && std::ranges::none_of(all, [](auto& e) { return contains(e.title, L"Cumulative Update"); }))
        throw CatalogUnreadable("The Microsoft Update Catalog answered, but with no patch called \"Cumulative Update\". It may have answered in another language. Search again.");
    return all;
}

}

std::vector<CatalogEntry> parseSearch(std::string_view html) { return inEnglish(rowsOf(html)); }

std::vector<CatalogFile> parseDownloadDialog(std::string_view html) {
    static const std::regex line(R"(downloadInformation\[0\]\.files\[(\d+)\]\.(url|sha256|digest|fileName)\s*=\s*'([^']*)')");
    // http:// links are upgraded and host-checked by the downloader, never fetched as is
    static const std::wregex nameOk(LR"(^[A-Za-z0-9._-]+\.(msu|cab)$)");
    std::map<int, CatalogFile> files;
    for (std::cregex_iterator it(html.data(), html.data() + html.size(), line), end; it != end; ++it) {
        auto& f = files[number<int>((*it)[1].str())];
        std::string key = (*it)[2], value = (*it)[3];
        if (key == "url") f.url = wide(value);
        else if (key == "fileName") f.name = wide(value);
        else if (key == "sha256") f.sha256 = base64ToHex(value);
        else f.sha1 = base64ToHex(value);
    }
    std::vector<CatalogFile> out;
    for (auto& [i, f] : files) {
        if (!(f.url.starts_with(L"https://") || f.url.starts_with(L"http://")) || !std::regex_match(f.name, nameOk)) throw CatalogUnreadable(kNoRead);
        out.push_back(std::move(f));
    }
    if (out.empty()) throw CatalogUnreadable(kNoRead);
    return out;
}

std::vector<CatalogEntry> searchPages(const std::function<std::string(size_t page)>& get) {
    static const std::regex count(R"(searchDuration">[^<]*\(page (\d+) of (\d+)\))");
    const auto first = get(0);
    auto all = rowsOf(first);
    std::smatch m;
    const auto pages = std::regex_search(first, m, count) ? number<uint32_t>(m[2].str()) : 1;
    if (pages > 40) throw CatalogUnreadable(kNoRead);      // the catalog gives no more than 1000 rows
    for (uint32_t n = 1; n < pages; n++) {
        const auto page = get(n);
        auto more = rowsOf(page);
        if (more.empty() || !std::regex_search(page, m, count) || number<uint32_t>(m[1].str()) != n + 1) throw CatalogUnreadable(kNoRead);      // not another page once more
        std::ranges::move(more, std::back_inserter(all));
    }
    return inEnglish(std::move(all));
}

namespace {

const wchar_t* productOf(uint32_t family) { return family < 22000 ? L"Windows 10" : L"Windows 11"; }

std::vector<CatalogEntry> findMonthOf(uint32_t family, const std::wstring& version, std::string_view yyyyMm, Progress& progress) {
    auto found = search("Cumulative Update " + utf8(productOf(family)) + " version " + utf8(version) + " x64 " + std::string(yyyyMm), progress);
    std::erase_if(found, [&](auto& e) { return !isWanted(e) || !isFor(e, family, version) || !utf8(e.title).starts_with(yyyyMm); });
    return found;
}

}

bool isFor(const CatalogEntry& e, uint32_t family, const std::wstring& version) { return contains(e.title, productOf(family)) && contains(e.title, version.c_str()); }

std::vector<std::wstring> newWindows(const std::vector<CatalogEntry>& entries) {
    static const std::wregex named(LR"(Windows (\d\d)(?:,? version (\d\dH\d))?\b)", std::regex::icase);
    std::set<std::wstring> known{L"21H2"}, found;
    for (uint32_t family : {22621, 26100, 28000}) known.insert(versionsOfFamily(family).begin(), versionsOfFamily(family).end());
    for (auto& e : entries) {
        std::wsmatch m;
        if (!isWanted(e) || !std::regex_search(e.title, m, named)) continue;
        const int number = std::stoi(m[1].str());
        const auto version = m[2].str();
        if (number > 11 || (number == 11 && !version.empty() && !known.contains(version))) found.insert(L"Windows " + m[1].str() + (version.empty() ? L"" : L" " + version));
    }
    return {found.begin(), found.end()};
}

std::vector<std::wstring> findNewWindows(std::string_view yyyyMm, Progress& progress) {
    static const std::regex monthRe(R"(\d{4}-\d{2})");
    try {
        std::string month(yyyyMm);
        if (!std::regex_match(month, monthRe)) throw Error("The month must look like 2026-12.");
        auto found = search("Cumulative Update Windows x64 " + month, progress);
        if (std::ranges::none_of(found, isWanted)) {
            const int n = std::stoi(month) * 12 + std::stoi(month.substr(5)) - 2;                // counted from 0
            char before[16];
            snprintf(before, sizeof before, "%04d-%02d", n / 12, n % 12 + 1);
            found = search(std::string("Cumulative Update Windows x64 ") + before, progress);
        }
        return newWindows(found);
    }
    catch (const std::exception& e) { if (progress.log) progress.log(L"Whether there is a newer Windows could not be looked up: " + wide(e.what())); }
    return {};
}

// From then on, each month until now has some (seen on 2026-12-24)
std::string firstMonthOf(uint32_t family, const std::wstring& version) {
    if (family == 19041) return version == L"22H2" ? "2022-10" : "";
    if (family == 22621) return version == L"22H2" ? "2022-09" : version == L"23H2" ? "2023-09" : "";
    return version == L"25H2" ? "2025-08" : version == L"26H1" ? "2026-02" : version == L"26H2" ? "2026-08" : version == L"24H2" ? "2024-06" : "";
}

std::vector<CatalogEntry> findMonth(uint32_t family, std::string_view yyyyMm, Progress& progress) {
    static const std::regex monthRe(R"(\d{4}-\d{2})");
    const auto& versions = versionsOfFamily(family);
    if (versions.empty()) throw Error("Unknown Windows family " + std::to_string(family) + ".");
    if (!std::regex_match(yyyyMm.begin(), yyyyMm.end(), monthRe)) throw Error("The month must look like 2026-12.");
    std::vector<CatalogEntry> all;
    for (auto& v : versions) std::ranges::move(findMonthOf(family, v, yyyyMm, progress), std::back_inserter(all));
    return mergeByKb(std::move(all));
}

std::vector<CatalogEntry> findAll(uint32_t family, std::string_view until, Progress& progress, const MonthSearch& given, std::vector<CatalogMonth>* odd) {
    static const std::regex untilRe(R"(\d{4}-\d{2}(-\d{2})?)");
    if (versionsOfFamily(family).empty()) throw Error("Unknown Windows family " + std::to_string(family) + ".");
    if (!std::regex_match(until.begin(), until.end(), untilRe)) throw Error("The month must look like 2026-12.");
    using namespace std::chrono;
    auto monthOf = [](std::string_view s) { return year(number<int>(s.substr(0, 4))) / month(number<unsigned>(s.substr(5, 2))); };
    const auto lastMonth = until.substr(0, 7);
    const auto to = monthOf(until) / day(until.size() > 7 ? number<unsigned>(until.substr(8)) : 28);         // a month alone is one that is over
    if (!to.ok()) throw Error("The month must look like 2026-12.");
    const bool begun = sys_days(to) <= sys_days(monthOf(until) / Tuesday[2]);         // Microsoft's day of updates, in all time zones
    const MonthSearch search = given ? given : [family](const std::wstring& version, const std::string& month, Progress& p) { return findMonthOf(family, version, month, p); };
    std::string from = "9999";
    for (auto& v : versionsOfFamily(family)) from = std::min(from, firstMonthOf(family, v));
    std::vector<CatalogMonth> months;                     // each of each version
    for (int n = std::stoi(from) * 12 + std::stoi(from.substr(5)) - 1;; n++) {
        char text[16];
        snprintf(text, sizeof text, "%04d-%02d", n / 12, n % 12 + 1);
        if (text > lastMonth) break;
        for (auto& v : versionsOfFamily(family)) if (text >= firstMonthOf(family, v)) months.push_back({v, text});
    }
    std::vector<CatalogEntry> all;
    std::vector<CatalogMonth> empty;
    std::map<std::wstring, std::string> newest;           // the last month of a version that has something
    std::mutex lock;                                      // of these, error and done
    std::exception_ptr error;
    size_t done = 0;
    std::atomic<size_t> next = 0, again = 0;
    Progress shared;                                      // of all threads: only its cancel is used
    auto work = [&] {
        for (size_t i; !shared.cancel && (i = next++) < months.size();) for (int tries = 1;; tries++) {
            try {
                const auto& [version, month] = months[i];
                auto found = search(version, month, shared);
                if (found.empty() && tries < 5) throw CatalogUnreadable(kNoRead);      // in an outage the catalog says that there is nothing
                std::lock_guard l(lock);
                if (!found.empty()) newest[version] = std::max(newest[version], month);
                else empty.push_back(months[i]);
                std::ranges::move(found, std::back_inserter(all));
                done++;
                break;
            }
            catch (const CatalogUnreadable&) {
                // It refuses pages for some seconds when it is asked a lot
                for (int wait = given ? 1 : 250 << tries; tries < 5 && wait > 0 && !shared.cancel; wait -= 25) std::this_thread::sleep_for(std::chrono::milliseconds(25));
                if (tries < 5 && !shared.cancel) { again++; continue; }
                std::lock_guard l(lock); if (!error) error = std::current_exception();
            }
            catch (...) { std::lock_guard l(lock); if (!error) error = std::current_exception(); }
            shared.cancel = true;
            break;
        }
    };
    if (progress.log) progress.log(L"Searching the catalog from " + wide(months.empty() ? "" : months.front().month) + L" to " + wide(lastMonth));
    {
        std::vector<std::jthread> threads;
        for (size_t i = 0; i < std::min<size_t>(12, months.size()); i++) threads.emplace_back(work);
        for (bool end = false; !end;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (progress.cancel) shared.cancel = true;
            size_t now;
            { std::lock_guard l(lock); now = done; }
            if (progress.step) progress.step(L"Searching the catalog", now, months.size());
            end = now == months.size() || shared.cancel;
        }
    }
    if (again && progress.log) progress.log(L"Pages of the catalog that were asked for again: " + std::to_wstring(again));
    progress.check();
    if (error) std::rethrow_exception(error);
    std::ranges::sort(empty);
    for (auto& e : empty) {
        if (progress.log) progress.log(L"The catalog gave nothing for " + e.version + L" " + wide(e.month));
        const auto first = firstMonthOf(family, e.version);
        const bool ended = e.month > newest[e.version] && !first.empty() && monthOf(e.month) >= monthOf(first) + years(3);       // Microsoft supports a version for up to three years after its release, which is some months after that
        if (odd && !ended && !(begun && e.month == lastMonth)) odd->push_back(e);
    }
    return mergeByKb(std::move(all));
}

std::vector<CatalogEntry> findKb(std::wstring_view typed, Progress& progress) {
    static const std::wregex kbRe(LR"(^(KB)?(\d{5,8})$)", std::regex::icase);
    std::wstring s(typed), kb;
    std::wsmatch m;
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    while (!s.empty() && iswspace(s.front())) s.erase(0, 1);
    if (!std::regex_match(s, m, kbRe)) throw Error("Type a KB number such as KB5143579.");
    kb = L"KB" + m[2].str();
    auto found = search("Cumulative Update " + utf8(kb), progress);   // with the number alone every second answer is in another language, see parseSearch
    std::erase_if(found, [&](auto& e) { return e.kb != kb || !isWanted(e); });
    return mergeByKb(std::move(found));
}

std::vector<CatalogFile> filesOf(const CatalogEntry& e, Progress& progress) {
    progress.check();
    std::string json = R"([{"size":0,"languages":"","uidInfo":")" + e.id + R"(","updateID":")" + e.id + R"("}])";
    auto files = parseDownloadDialog(http(L"POST", L"/DownloadDialog.aspx", "updateIDs=" + percentEncode(json), progress));
    std::wstring kb = lower(e.kb);
    std::stable_partition(files.begin(), files.end(), [&](auto& f) { return lower(f.name).find(kb) == std::wstring::npos; });
    return files;
}

void setProxy(const std::wstring& to) { std::lock_guard l(gProxyLock); gProxy = to; }
std::wstring proxy() { std::lock_guard l(gProxyLock); return gProxy; }

}
