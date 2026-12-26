#pragma once
#include <map>
#include "util.h"

namespace forge {

struct CatalogEntry { std::string id; std::wstring title, kb; std::string date; uint64_t size; uint32_t ubr; bool preview, dotnet; std::vector<std::wstring> versions; };
    // kb "KB5143579"; date "2026-12-10"; ubr from "(26200.10251)", 0 if absent; versions: that its titles name, "24H2", "25H2", "2004"
struct CatalogFile { std::wstring url, name; std::string sha256, sha1; };   // hashes as hex, "" if absent

struct CatalogUnreadable : Error { using Error::Error; };  // no connection, or a page that is not as expected
struct CatalogBusy : CatalogUnreadable { using CatalogUnreadable::CatalogUnreadable; };     // it asks to wait some minutes. Asking again at once makes that longer

void setProxy(const std::wstring&);                       // of the catalog and the downloads, "host:port"; "" for the one of Windows
std::wstring proxy();

std::vector<CatalogEntry> parseSearch(std::string_view html);             // throws CatalogUnreadable if the page is not a results page
struct CatalogPage { std::vector<CatalogEntry> rows; uint32_t number = 1, pages = 1; std::string all; };        // up to 25 rows. number: from 1. all: how many rows the search has, "" if the page does not say it
CatalogPage parsePage(std::string_view html);             // the same, for one of several pages
std::vector<CatalogFile> parseDownloadDialog(std::string_view html);
bool isWanted(const CatalogEntry&);
bool isFor(const CatalogEntry&, uint32_t family);         // its title names a version of this family. "22H2" is one of Windows 10 and of Windows 11
std::vector<std::wstring> newWindows(const std::vector<CatalogEntry>&);     // those in the titles that this program does not know: "Windows 11 27H2", "Windows 12"
// The same for all updates of a month, or of the one before it while it has none. Never throws an Error: without it only the note is missing, and the log says why
std::vector<std::wstring> findNewWindows(std::string_view yyyyMm, Progress&);
std::vector<CatalogEntry> findMonth(uint32_t family, std::string_view yyyyMm, Progress&);   // merged by kb, newest first
std::vector<CatalogEntry> searchPages(const std::function<std::string(size_t page)>& get);          // a search of the catalog has up to 25 rows on a page. page: from 0. CatalogUnreadable if one is missing
std::string monthOf(const CatalogEntry&);                 // "2026-12", as its title begins. "" if it does not. The date can be that of a later correction
std::string firstMonthOf(uint32_t family, const std::wstring& version);     // the first month that the catalog has updates of; "" if the version is not known
// A month without updates. version: "25H2"; for Windows 10, whose versions have the same updates, always the last one. month: "2026-11"; "" if a search for the version gave nothing at all.
// gone: later months have some, so Microsoft has taken them back
struct CatalogMonth { std::wstring version; std::string month; bool gone = false; auto operator<=>(const CatalogMonth&) const = default; };
using CatalogKept = std::map<std::pair<std::wstring, uint32_t>, CatalogPage>;                    // pages that were read, by version and number
using PageSearch = std::function<CatalogPage(const std::wstring& version, uint32_t number, Progress&)>;
// All updates of the family, with one search for each of its versions. Three pages at the same time. One that cannot be read, or a search without results, is tried five times. If a page cannot be read then, nothing is returned.
// until: today, or a month that is over. Only for odd: the months until then that have nothing although they should. Not those from three years after the release of a version, if nothing came later: support has ended. Not the last one, if until is a day before Microsoft's day of updates is over
// kept: what was read before an error, so that the next call asks only for the rest. Empty after a search that is complete
size_t ownFiles(const CatalogEntry&, const std::vector<CatalogFile>&);         // how many of filesOf(), from the end, are of the update itself. An update for several versions of .NET can be made of files that have the numbers of others
std::vector<CatalogEntry> findAll(uint32_t family, std::string_view until, Progress&, const PageSearch& = {}, std::vector<CatalogMonth>* odd = nullptr, CatalogKept* kept = nullptr);      // PageSearch: for tests
std::vector<CatalogEntry> findKb(std::wstring_view typed, Progress&);     // "5143579" or "KB5143579", else Error
std::vector<CatalogFile> filesOf(const CatalogEntry&, Progress&);         // the entry's own file last

}
