#include "history.h"
#include "components.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>
#include <unordered_set>

namespace fs = std::filesystem;

namespace forge {

namespace {

const wchar_t* const kColumns[] = {L"Build", L"Edition", L"Loaded", L"FilesAdded", L"FilesReplaced", L"FilesSkipped", L"GB", L"Source", L"ImageId"};
constexpr size_t kColumnCount = std::size(kColumns);

bool same(std::wstring_view a, std::wstring_view b) { return NoCaseEqual()(std::wstring(a), std::wstring(b)); }

// Import-Csv rules: quoted fields may hold commas, doubled quotes and line breaks; blank lines are skipped
std::vector<std::vector<std::wstring>> parseCsv(const std::wstring& s, const std::wstring& file) {
    std::vector<std::vector<std::wstring>> records;
    std::vector<std::wstring> rec;
    std::wstring field;
    bool quoted = false;
    auto endRecord = [&] {
        rec.push_back(std::move(field)); field.clear();
        if (rec.size() > 1 || !rec[0].empty()) records.push_back(std::move(rec));
        rec.clear();
    };
    for (size_t i = 0; i < s.size(); i++) {
        wchar_t c = s[i];
        if (quoted) {
            if (c != L'"') field += c;
            else if (i + 1 < s.size() && s[i + 1] == L'"') { field += c; i++; }
            else quoted = false;
        }
        else if (c == L'"') quoted = true;
        else if (c == L',') { rec.push_back(std::move(field)); field.clear(); }
        else if (c == L'\n') endRecord();
        else if (c != L'\r') field += c;
    }
    if (quoted) throw Error("A quote is not closed in " + utf8(file) + ".");
    if (!field.empty() || !rec.empty()) endRecord();
    return records;
}

uint64_t number(const std::wstring& s, const std::wstring& file) {
    if (s.empty()) return 0;                              // older rows have FilesSkipped empty
    if (s.size() > 18 || !std::ranges::all_of(s, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        throw Error("\"" + utf8(s) + "\" is not a number, in " + utf8(file) + ".");
    return std::stoull(s);
}

std::wstring quote(const std::wstring& s) {
    std::wstring q = L"\"";
    for (wchar_t c : s) { if (c == L'"') q += L'"'; q += c; }
    return q + L"\"";
}

// Moves a finished temp file over its target. A locked target is retried for retryFor, as Excel may let go; the temp never outlives a failure
// unless it is the only copy left.
void swapIn(const std::wstring& target, const std::wstring& temp) {
    DWORD error = 0;
    for (auto until = std::chrono::steady_clock::now() + History::retryFor;; std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
        // IGNORE_MERGE_ERRORS: copying the old file's ACL needs WRITE_DAC, which a share with Change permission does not give
        if (present(target) ? ReplaceFileW(longPath(target).c_str(), longPath(temp).c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)
                            : MoveFileExW(longPath(temp).c_str(), longPath(target).c_str(), 0)) return;
        error = GetLastError();
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) || std::chrono::steady_clock::now() > until) break;
    }
    // ReplaceFileW can fail after removing the original (1175, 1176): then the temp is the only copy
    if (!present(target)) {
        if (MoveFileExW(longPath(temp).c_str(), longPath(target).c_str(), 0)) return;
        throw Error(errorText("Cannot update", target, error) + ". The new content is kept in " + utf8(temp) + ".");
    }
    DeleteFileW(longPath(temp).c_str());
    throw Error(errorText("Cannot update", target, error) + ".");
}

std::wstring now() {
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t b[32]; swprintf(b, std::size(b), L"%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    return b;
}

}

std::wstring gbText(uint64_t bytes) {
    char b[48];
    snprintf(b, sizeof b, "%.2f", std::nearbyint(bytes / 1073741824.0 * 100) / 100);   // half to even, as .NET does
    std::string s = b;
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return wide(s);
}

History::History(std::wstring root) : root_(std::move(root)) {}

std::wstring History::listPath(std::wstring_view id) const {
    std::wstring name(id);
    std::ranges::replace_if(name, [](wchar_t c) { return c == L'/' || c == L'\\' || c == L':'; }, L'_');
    return joinPath(joinPath(root_, L"builds"), name + L".txt");
}

std::vector<Row> History::rows() const {
    auto csv = joinPath(root_, L"builds.csv");
    return present(csv) ? rowsOf(readFile(csv), csv) : std::vector<Row>();
}

std::vector<Row> rowsOf(const std::vector<uint8_t>& bytes, const std::wstring& csv) {
    size_t bom = bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
    auto records = parseCsv(wide({reinterpret_cast<const char*>(bytes.data()) + bom, bytes.size() - bom}), csv);
    if (records.empty()) return {};
    bool header = records[0].size() == kColumnCount;
    for (size_t i = 0; header && i < kColumnCount; i++) header = same(records[0][i], kColumns[i]);
    if (!header) throw Error("The columns in " + utf8(csv) + " are not the ones of a builds list.");
    std::vector<Row> rows;
    for (size_t i = 1; i < records.size(); i++) {
        auto& f = records[i];
        if (f.size() != kColumnCount) throw Error("Line " + std::to_string(i + 1) + " of " + utf8(csv) + " does not have " + std::to_string(kColumnCount) + " columns.");
        rows.push_back({f[0], f[1], f[2], number(f[3], csv), number(f[4], csv), number(f[5], csv), f[6], f[7], f[8]});
    }
    return rows;
}

bool History::isLoaded(std::wstring_view id, std::wstring_view build) const {
    std::error_code ec;
    bool anyFolder = false;
    for (fs::directory_iterator it(longPath(joinPath(root_, L"WinSxS")), ec), end; !ec && it != end && !anyFolder; it.increment(ec))
        anyFolder = it->is_directory(ec);
    return anyFolder && isLoadedIn(rows(), id, build);
}

bool isLoadedIn(const std::vector<Row>& rows, std::wstring_view id, std::wstring_view build) {
    for (size_t i = 0; i < rows.size(); i++) {
        if (!same(rows[i].id, id) || (!build.empty() && !same(rows[i].build, build))) continue;
        // Files were left out: worth another try only if something was added since
        return !(rows[i].skipped && std::any_of(rows.begin() + i + 1, rows.end(), [](const Row& r) { return r.added; }));
    }
    return false;
}

void History::add(Row row, const std::vector<std::wstring>& components) {
    if (row.loaded.empty()) row.loaded = now();
    auto kept = rows();
    std::erase_if(kept, [&](const Row& r) { return same(r.id, row.id) && same(r.build, row.build); });
    std::string list;
    std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual> names;
    auto put = [&](const std::wstring& name) { if (names.insert(name).second) list += utf8(name) + "\n"; };
    for (auto& c : components) put(c);
    // An image updated in place keeps its ID, so its builds share this list: it must not lose what the others need
    bool exact = true;
    if (auto other = std::ranges::find_if(kept, [&](const Row& r) { return same(r.id, row.id); }); other != kept.end()) {
        auto shared = componentsOf(*other);
        exact = shared.exact;
        for (auto& c : shared.names) put(c);
    }
    auto path = listPath(row.id), temp = path + L".tmp";
    std::error_code ec;
    fs::create_directories(longPath(joinPath(root_, L"builds")), ec);
    writeFlushed(temp, exact ? withChecksum(list) : list);                     // without the checksum it does not count as the whole list
    // The list first: beside an old row a new list is right, as its files are in. An old list beside a new row would let a clean-up remove them
    swapIn(path, temp);
    kept.push_back(std::move(row));
    write(kept);
}

ComponentList History::componentsOf(const Row& row) const {
    if (!present(listPath(row.id))) return {};
    auto bytes = readFile(listPath(row.id));
    std::string_view all(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    auto checked = checkedLines(all);
    ComponentList list{{}, checked.has_value()};
    std::wstring text = wide(checked.value_or(all));
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find(L'\n', at), text.size());
        std::wstring line = text.substr(at, end - at);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (parseComponent(line)) list.names.push_back(line);
        else list.exact = false;
        at = end + 1;
    }
    if (list.names.empty()) list.exact = false;           // a patch that held nothing
    return list;
}

void History::keepOnly(const std::function<bool(const Row&)>& keep) {
    auto all = rows();
    std::vector<Row> kept, dropped;
    for (auto& r : all) (keep(r) ? kept : dropped).push_back(r);
    write(kept);
    for (auto& r : dropped)                               // the list goes with the last row of its image
        if (std::none_of(kept.begin(), kept.end(), [&](const Row& k) { return same(k.id, r.id); })) {
            std::error_code ec;
            fs::remove(longPath(listPath(r.id)), ec);
        }
}

// Written beside and swapped in, so a crash or a full disk never leaves half a file
void History::write(const std::vector<Row>& rows) const {
    auto csv = joinPath(root_, L"builds.csv"), temp = csv + L".tmp";
    std::wstring text = L"\uFEFF";
    auto line = [&](const std::vector<std::wstring>& f) {
        for (size_t i = 0; i < f.size(); i++) text += (i ? L"," : L"") + quote(f[i]);
        text += L"\r\n";
    };
    line({std::begin(kColumns), std::end(kColumns)});
    for (auto& r : rows)
        line({r.build, r.edition, r.loaded, std::to_wstring(r.added), std::to_wstring(r.replaced), std::to_wstring(r.skipped), r.gb, r.source, r.id});
    auto bytes = utf8(text);                              // the BOM character becomes the three BOM bytes
    writeFlushed(temp, bytes);
    swapIn(csv, temp);
}

}
