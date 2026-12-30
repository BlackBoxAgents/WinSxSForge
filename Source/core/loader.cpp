#include "loader.h"
#include "details.h"
#include "iso.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <tuple>

namespace forge {

void recordLoad(const std::wstring& build, const std::wstring& edition, const MoveResult& r, uint64_t skipped, const std::wstring& shownAs, const std::wstring& id,
                const std::vector<std::wstring>& components, RepairSource& source, Progress& progress) {
    try { source.history().add({build, edition, L"", r.added, r.replaced, skipped, gbText(r.bytes), shownAs, id}, components); }
    catch (const Error& e) { throw Error("This load could not be recorded, so it does not count as loaded. Load it again. " + std::string(e.what())); }
    progress.addedBytes[id + L" " + build] = r.bytes;
    if (source.unlisted && (r.added || r.replaced)) source.unlisted--;
    char gb[32];
    snprintf(gb, sizeof gb, "%.2f", r.bytes / 1073741824.0);
    if (progress.log) progress.log(L"Done: " + std::to_wstring(r.added) + L" added, " + std::to_wstring(r.replaced) + L" compressed files replaced by whole ones, " + wide(gb) + L" GB");
}

void loadFiles(const std::vector<std::wstring>& files, RepairSource& source, Progress& progress) {
    source.requireReady();
    auto hasExtension = [](const std::wstring& file, const wchar_t* extension) { return NoCaseEqual()(std::filesystem::path(file).extension().wstring(), extension); };
    // Images first, then updates by version: later ones build on files from KB5043080, whatever the file dates are
    auto isUpdate = [&](const std::wstring& file) { return hasExtension(file, L".msu") || hasExtension(file, L".cab"); };
    const bool several = std::ranges::count_if(files, isUpdate) > 1;           // only then does it matter what is in them
    std::vector<std::tuple<LoadKey, uint64_t, std::wstring>> sorted;
    for (auto& f : files) {
        progress.check();
        WIN32_FILE_ATTRIBUTE_DATA a{};                    // a missing file is reported when it is loaded
        GetFileAttributesExW(longPath(f).c_str(), GetFileExInfoStandard, &a);
        LoadKey key{isUpdate(f) ? 3 : 0};
        if (several && isUpdate(f)) try { key = loadKey(peekUpdate(f, 0, progress), loadOrder(f)); }
            catch (const std::exception&) {}              // a damaged file is reported when it is loaded, too
        sorted.emplace_back(key, (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime, f);
    }
    std::ranges::sort(sorted);

    size_t failed = 0;
    std::string list;
    for (auto& [order, time, file] : sorted) {
        progress.check();
        try {
            if (isUpdate(file)) addPackage(file, source, progress);
            else if (hasExtension(file, L".iso")) {
                MountedIso iso(file);
                addImage(iso.installImage(), file, source, progress);
            }
            else addImage(file, file, source, progress);
        }
        catch (const std::exception& e) {
            std::string name = utf8(std::filesystem::path(file).filename().wstring());
            failed++;
            list += "\n  " + name + ": " + e.what();
            if (progress.warn) progress.warn(wide(name + " not loaded: " + e.what()));
        }
    }
    if (failed) throw Error(std::to_string(failed) + " of " + std::to_string(files.size()) + " file(s) not loaded:" + list);
}

}
