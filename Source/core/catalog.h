#pragma once
#include "util.h"

namespace forge {

struct CatalogEntry { std::string id; std::wstring title, kb; std::string date; uint64_t size; uint32_t ubr; bool preview, dotnet; std::vector<std::wstring> versions; };
    // kb "KB5143579"; date "2026-12-10"; ubr from "(26200.10251)", 0 if absent; versions: that its titles name, "24H2", "25H2"
struct CatalogFile { std::wstring url, name; std::string sha256, sha1; };   // hashes as hex, "" if absent

struct CatalogUnreadable : Error { using Error::Error; };  // no connection, or a page that is not as expected

void setProxy(const std::wstring&);                       // of the catalog and the downloads, "host:port"; "" for the one of Windows
std::wstring proxy();

std::vector<CatalogEntry> parseSearch(std::string_view html);             // throws CatalogUnreadable if the page is not a results page
std::vector<CatalogFile> parseDownloadDialog(std::string_view html);
bool isWanted(const CatalogEntry&);
bool isFor(const CatalogEntry&, uint32_t family, const std::wstring& version);           // its title names this version of this Windows
std::vector<std::wstring> newWindows(const std::vector<CatalogEntry>&);     // those in the titles that this program does not know: "Windows 11 27H2", "Windows 12"
// The same for all updates of a month, or of the one before it while it has none. Never throws an Error: without it only the note is missing, and the log says why
std::vector<std::wstring> findNewWindows(std::string_view yyyyMm, Progress&);
std::vector<CatalogEntry> findMonth(uint32_t family, std::string_view yyyyMm, Progress&);   // merged by kb, newest first
std::vector<CatalogEntry> searchPages(const std::function<std::string(size_t page)>& get);          // a search of the catalog has up to 25 rows on a page. page: from 0. CatalogUnreadable if one is missing
struct CatalogMonth { std::wstring version; std::string month; auto operator<=>(const CatalogMonth&) const = default; };        // "25H2", "2026-11"
std::string firstMonthOf(uint32_t family, const std::wstring& version);     // the first month that the catalog has updates of; "" if the version is not known
// All months of each version of the family until a month or a day, several at the same time. A month that cannot be read, or that has nothing, is tried five times. If it cannot be read then, nothing is returned.
// odd: the months that have nothing although they should. Not those from three years after the first one, if nothing came later: support has ended. Not the last one, if until is a day before Microsoft's day of updates is over
using MonthSearch = std::function<std::vector<CatalogEntry>(const std::wstring& version, const std::string& yyyyMm, Progress&)>;
std::vector<CatalogEntry> findAll(uint32_t family, std::string_view until, Progress&, const MonthSearch& = {}, std::vector<CatalogMonth>* odd = nullptr);      // MonthSearch: for tests
std::vector<CatalogEntry> findKb(std::wstring_view typed, Progress&);     // "5143579" or "KB5143579", else Error
std::vector<CatalogFile> filesOf(const CatalogEntry&, Progress&);         // the entry's own file last

}
