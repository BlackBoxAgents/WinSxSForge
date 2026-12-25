#include "wim.h"
#include <windows.h>
#include <wimlib.h>
#include <algorithm>
#include <exception>
#include <functional>

namespace forge {

namespace {

[[noreturn]] void fail(const char* verb, int code, const std::string& more = "") {
    throw Error(std::string("wimlib ") + verb + " failed: " + utf8(wimlib_get_error_string((wimlib_error_code)code)) + more);
}

// A \\.\ path is a device (a mounted ISO) and must stay as it is
std::wstring systemPath(const std::wstring& file) { return file.starts_with(L"\\\\.\\") ? file : longPath(file); }

// An exception must not unwind through libwim, which would never clean up: it is kept and thrown again after the call
struct Extraction { Progress& progress; std::exception_ptr thrown; };
struct Listing { std::vector<WimEntry> entries; std::exception_ptr thrown; };

wimlib_progress_status onProgress(wimlib_progress_msg message, wimlib_progress_info* info, void* context) {
    auto& [progress, thrown] = *static_cast<Extraction*>(context);
    if (progress.cancel) return WIMLIB_PROGRESS_STATUS_ABORT;
    if (progress.step) try {
        if (message == WIMLIB_PROGRESS_MSG_EXTRACT_FILE_STRUCTURE) progress.step(L"Creating files", info->extract.current_file_count, info->extract.end_file_count);
        if (message == WIMLIB_PROGRESS_MSG_EXTRACT_STREAMS) progress.step(L"Extracting", info->extract.completed_bytes, info->extract.total_bytes);
        if (message == WIMLIB_PROGRESS_MSG_EXTRACT_METADATA) progress.step(L"Finishing files", info->extract.current_file_count, info->extract.end_file_count);
        if (message == WIMLIB_PROGRESS_MSG_SCAN_END) progress.step(L"Listing files", info->scan.num_nondirs_scanned, info->scan.num_nondirs_scanned);
        if (message == WIMLIB_PROGRESS_MSG_UPDATE_END_COMMAND) progress.step(L"Finding what to change", info->update.completed_commands, info->update.total_commands);
        if (message == WIMLIB_PROGRESS_MSG_WRITE_STREAMS) progress.step(L"Compressing", info->write_streams.completed_bytes, info->write_streams.total_bytes);
        if (message == WIMLIB_PROGRESS_MSG_VERIFY_STREAMS) progress.step(L"Checking the WIM", info->verify_streams.completed_bytes, info->verify_streams.total_bytes);
    }
    catch (...) { thrown = std::current_exception(); return WIMLIB_PROGRESS_STATUS_ABORT; }
    return WIMLIB_PROGRESS_STATUS_CONTINUE;
}

int onEntry(const wimlib_dir_entry* e, void* context) {
    auto& [entries, thrown] = *static_cast<Listing*>(context);
    // The first stream is the file itself; later ones are alternate streams
    try { entries.push_back({e->full_path, (e->attributes & WIMLIB_FILE_ATTRIBUTE_DIRECTORY) != 0, e->streams[0].resource.uncompressed_size, e->last_write_time.tv_sec * 10000000 + e->last_write_time.tv_nsec / 100 + 116444736000000000}); }
    catch (...) { thrown = std::current_exception(); return -1; }
    return 0;
}

// Calls libwim with the progress function in place. disk: the folder it writes to, "" if none
void reported(WIMStruct* wim, Progress& progress, const char* verb, const std::wstring& disk, const std::function<int()>& call) {
    Extraction extraction{progress, nullptr};
    wimlib_register_progress_function(wim, onProgress, &extraction);
    SetLastError(ERROR_SUCCESS);
    int rc = call();
    DWORD error = GetLastError();
    wimlib_register_progress_function(wim, nullptr, nullptr);
    if (extraction.thrown) std::rethrow_exception(extraction.thrown);
    if (rc == WIMLIB_ERR_ABORTED_BY_PROGRESS) throw Cancelled{};
    if (!rc) return;
    auto full = disk.empty() ? "" : diskFullText(disk, error);                 // wimlib's text never says so
    fail(verb, rc, full.empty() ? "" : ". " + full);
}

// VERBOSE prints nothing: it calls onProgress for every file, so that Cancel works. DISM does not use the ACLs
const int kAdd = WIMLIB_ADD_FLAG_NO_ACLS | WIMLIB_ADD_FLAG_NORPFIX | WIMLIB_ADD_FLAG_VERBOSE;

void describeAndWrite(WIMStruct* wim, int image, const std::wstring& description, const std::wstring& file, Progress& progress) {
    if (int rc = wimlib_set_image_descripton(wim, image, description.c_str())) fail("description", rc);      // its real name
    reported(wim, progress, "write", file.substr(0, file.rfind(L'\\')), [&] { return wimlib_write(wim, longPath(file).c_str(), WIMLIB_ALL_IMAGES, WIMLIB_WRITE_FLAG_FSYNC, 0); });
}

}

void loadWimlib() {
    // Loaded by full path first; the delay-loaded functions then find it by name
    static const bool loaded = [] {
        auto path = toolPath(L"libwim-15.dll");
        if (!LoadLibraryW(path.c_str())) throw Error(errorText("Cannot load", path, GetLastError()) + ". The Tools folder must be beside the program.");
        return true;
    }();
    (void)loaded;
}

Wim::Wim(const std::wstring& file, Progress& progress) : files_{file}, progress_(progress) {
    loadWimlib();
    if (int rc = wimlib_open_wim(systemPath(file).c_str(), 0, &wim_)) fail("open", rc);
    try { openParts(); }
    catch (...) { wimlib_free(wim_); throw; }             // no destructor runs
}

// Only the first part has the lists; the data is in all of them
void Wim::openParts() {
    wimlib_wim_info info;
    if (int rc = wimlib_get_wim_info(wim_, &info)) fail("info", rc);
    if (info.total_parts <= 1) return;
    const auto first = files_[0];
    auto nameOf = [](const std::wstring& path) { return utf8(path.substr(path.rfind(L'\\') + 1)); };
    if (info.part_number != 1) throw Error(nameOf(first) + " is part " + std::to_string(info.part_number) + " of a split WIM. Choose the first part.");
    size_t dot = std::min(first.rfind(L'.'), first.size());
    std::vector<std::wstring> paths;
    for (int i = 2; i <= info.total_parts; i++) {
        files_.push_back(first.substr(0, dot) + std::to_wstring(i) + first.substr(dot));
        paths.push_back(systemPath(files_.back()));
        if (GetFileAttributesW(paths.back().c_str()) == INVALID_FILE_ATTRIBUTES)
            throw Error(errorText("Cannot open", files_.back(), GetLastError()) + ". It is part " + std::to_string(i) + " of " + std::to_string(info.total_parts) + " of " + nameOf(first) + ", and all are needed.");
    }
    std::vector<const wchar_t*> list;
    for (auto& p : paths) list.push_back(p.c_str());
    if (int rc = wimlib_reference_resource_files(wim_, list.data(), (unsigned)list.size(), 0, 0)) fail("open", rc);
}

Wim::~Wim() { wimlib_free(wim_); }

std::wstring Wim::guid() const {
    wimlib_wim_info info;
    if (int rc = wimlib_get_wim_info(wim_, &info)) fail("info", rc);
    std::wstring s = L"0x";
    for (uint8_t b : info.guid) { s += L"0123456789abcdef"[b >> 4]; s += L"0123456789abcdef"[b & 15]; }
    return s;
}

std::vector<WimImage> Wim::images() const {
    wimlib_wim_info info;
    if (int rc = wimlib_get_wim_info(wim_, &info)) fail("info", rc);
    std::vector<WimImage> images;
    for (int i = 1; i <= (int)info.image_count; i++) {
        auto get = [&](const wchar_t* name) { auto v = wimlib_get_image_property(wim_, i, name); return std::wstring(v ? v : L""); };
        auto number = [&](const wchar_t* name) { return (uint32_t)wcstoul(get(name).c_str(), nullptr, 10); };
        images.push_back({i, get(L"WINDOWS/EDITIONID"), get(L"WINDOWS/ARCH"), number(L"WINDOWS/VERSION/BUILD"), number(L"WINDOWS/VERSION/SPBUILD"), get(L"WINDOWS/LANGUAGES/DEFAULT"), get(L"WINDOWS/INSTALLATIONTYPE")});
    }
    return images;
}

std::vector<WimEntry> Wim::list(int image, const std::wstring& path) const {
    Listing listing;
    int rc = wimlib_iterate_dir_tree(wim_, image, path.c_str(), WIMLIB_ITERATE_DIR_TREE_FLAG_RECURSIVE | WIMLIB_ITERATE_DIR_TREE_FLAG_CHILDREN, onEntry, &listing);
    if (listing.thrown) std::rethrow_exception(listing.thrown);
    if (rc) fail("dir", rc);
    return std::move(listing.entries);
}

void Wim::extract(int image, const std::vector<std::wstring>& paths, const std::wstring& target) {
    std::vector<const wchar_t*> list;
    for (auto& p : paths) list.push_back(p.c_str());
    // What the script's wimlib-imagex extract --no-acls --no-attributes --no-globs does
    reported(wim_, progress_, "extract", target, [&] {
        return wimlib_extract_paths(wim_, image, longPath(target).c_str(), list.data(), list.size(),
                                    WIMLIB_EXTRACT_FLAG_NO_ACLS | WIMLIB_EXTRACT_FLAG_NO_ATTRIBUTES | WIMLIB_EXTRACT_FLAG_NORPFIX);
    });
}

std::wstring Wim::name(int image) const { auto n = wimlib_get_image_name(wim_, image); return n ? n : L""; }
std::wstring Wim::description(int image) const { auto d = wimlib_get_image_description(wim_, image); return d ? d : L""; }
void Wim::verify() { reported(wim_, progress_, "verify", L"", [&] { return wimlib_verify_wim(wim_, 0); }); }

void captureWim(const std::wstring& file, const std::wstring& dir, const std::wstring& inside, const std::wstring& name, const std::wstring& description, Progress& progress) {
    loadWimlib();
    WIMStruct* wim = nullptr;
    if (int rc = wimlib_create_new_wim(WIMLIB_COMPRESSION_TYPE_LZX, &wim)) fail("create", rc);
    struct Free { WIMStruct* wim; ~Free() { wimlib_free(wim); } } free{wim};
    auto source = longPath(dir), target = inside;
    wimlib_capture_source place{source.data(), target.data(), 0};
    reported(wim, progress, "capture", L"", [&] { return wimlib_add_image_multisource(wim, &place, 1, name.c_str(), nullptr, kAdd); });
    describeAndWrite(wim, 1, description, file, progress);
}

void Wim::writeChanged(const std::wstring& file, int image, const std::vector<std::wstring>& gone, const std::vector<std::pair<std::wstring, std::wstring>>& added, const std::wstring& description) {
    // libwim takes the paths as wchar_t*, but does not change them
    std::vector<std::wstring> sources;
    for (auto& a : added) sources.push_back(longPath(a.first));
    std::vector<wimlib_update_command> commands;
    for (auto& path : gone) {
        wimlib_update_command c{WIMLIB_UPDATE_OP_DELETE, {}};
        c.delete_ = {const_cast<wchar_t*>(path.c_str()), WIMLIB_DELETE_FLAG_FORCE | WIMLIB_DELETE_FLAG_RECURSIVE};           // FORCE: it may have gone with its folder
        commands.push_back(c);
    }
    for (size_t i = 0; i < added.size(); i++) {
        wimlib_update_command c{WIMLIB_UPDATE_OP_ADD, {}};
        c.add = {sources[i].data(), const_cast<wchar_t*>(added[i].second.c_str()), nullptr, kAdd};
        commands.push_back(c);
    }
    if (!commands.empty()) reported(wim_, progress_, "update", L"", [&] { return wimlib_update_image(wim_, image, commands.data(), commands.size(), WIMLIB_UPDATE_FLAG_SEND_PROGRESS); });
    describeAndWrite(wim_, image, description, file, progress_);
}

}
