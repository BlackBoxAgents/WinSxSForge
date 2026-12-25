#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include "util.h"

namespace forge {

struct Row { std::wstring build, edition, loaded; uint64_t added, replaced, skipped; std::wstring gb, source, id; };

struct ComponentList { std::vector<std::wstring> names; bool exact = false; };       // exact: read whole and unchanged; without names there is no list

bool isLoadedIn(const std::vector<Row>&, std::wstring_view id, std::wstring_view build = L"");       // script Test-Loaded, 109-118, for these rows
std::wstring gbText(uint64_t bytes);                      // script's [math]::Round(bytes / 1GB, 2): "10.61", "5.2", "0"

std::vector<Row> rowsOf(const std::vector<uint8_t>& csv, const std::wstring& file);          // of builds.csv. Throws Error naming the file if it is damaged

class History {                                           // <root>\builds.csv and the lists in <root>\builds
public:
    static inline std::chrono::milliseconds retryFor{10000};   // how long a locked builds.csv is retried; tests shorten it
    explicit History(std::wstring root);
    std::vector<Row> rows() const;                        // throws Error naming the file if it cannot be read
    bool isLoaded(std::wstring_view id, std::wstring_view build = L"") const;   // the same for builds.csv; false while WinSxS has no folder
    void add(Row, const std::vector<std::wstring>& components);                 // script Add-Row, 120-125, plus the list; empty loaded = now
    ComponentList componentsOf(const Row&) const;         // of a damaged list what can still be read
    void keepOnly(const std::function<bool(const Row&)>&);
private:
    std::wstring root_;
    std::wstring listPath(std::wstring_view id) const;
    void write(const std::vector<Row>&) const;
};

}
