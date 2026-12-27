#include "images.h"
#include "components.h"
#include "details.h"
#include "source.h"
#include "wimbuild.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace forge {

namespace {

bool same(const std::wstring& a, const wchar_t* b) { return NoCaseEqual()(a, b); }
bool hasExtension(const std::wstring& path, const wchar_t* extension) { return same(fs::path(path).extension().wstring(), extension); }
std::wstring nameOf(const std::wstring& path) { return path.substr(path.rfind(L'\\') + 1); }

std::string whatIso(const MountedIso& iso) {
    for (auto name : {L"\\sources\\boot.wim", L"\\sources\\boot.esd", L"\\bootmgr"}) if (iso.has(name)) return " holds Windows setup or recovery files, but no Windows to install.";
    for (auto name : {L"\\casper", L"\\isolinux", L"\\syslinux", L"\\boot\\grub", L"\\boot\\syslinux", L"\\live", L"\\arch", L"\\pmagic", L"\\.disk"}) if (iso.has(name)) return " holds Linux, not Windows.";
    return " holds no Windows.";
}

// A split WIM has its number at a fixed place. One that cannot be read is shown, so that the user sees why
bool isLaterPart(const std::wstring& path) {
    HANDLE h = CreateFileW(longPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t header[42]{};
    DWORD n = 0;
    bool read = ReadFile(h, header, sizeof header, &n, nullptr) && n == sizeof header;
    CloseHandle(h);
    return read && std::string_view((const char*)header, 5) == "MSWIM" && (header[40] | header[41] << 8) > 1;
}

void lookInto(const std::wstring& dir, std::vector<std::wstring>& found, Progress& progress) {
    progress.check();
    std::vector<std::wstring> folders, files;
    std::error_code ec;
    for (fs::directory_iterator it(longPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code none;
        auto type = it->symlink_status(none).type();      // of a link: that it is one
        auto name = it->path().filename().wstring();
        if (type == fs::file_type::directory) folders.push_back(name);
        else if (type == fs::file_type::regular && isImageName(name)) files.push_back(name);
    }
    if (ec && progress.warn) progress.warn(wide(errorText("Cannot read", dir, ec.value())));
    for (auto* names : {&files, &folders}) std::ranges::sort(*names, [](auto& a, auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    for (auto& f : files) if (auto path = joinPath(dir, f); !hasExtension(f, L".swm") || !isLaterPart(path)) found.push_back(path);
    for (auto& f : folders) lookInto(joinPath(dir, f), found, progress);
}

}

bool isImageName(const std::wstring& path) { return hasExtension(path, L".iso") || hasExtension(path, L".wim") || hasExtension(path, L".esd") || hasExtension(path, L".swm"); }

std::vector<std::wstring> imagesUnder(const std::wstring& dir, Progress& progress) {
    std::vector<std::wstring> found;
    lookInto(dir, found, progress);
    return found;
}

OpenImage::OpenImage(const std::wstring& path, Progress& progress) {
    if (hasExtension(path, L".iso")) {
        iso_.emplace(path);
        std::wstring image;
        try { image = iso_->installImage(); }
        catch (const Error&) { throw NotWindows(utf8(nameOf(path)) + whatIso(*iso_)); }
        wim_ = std::make_unique<Wim>(image, progress);
    }
    else wim_ = std::make_unique<Wim>(path, progress);
}

ImageFile readImageFile(const std::wstring& path, Progress& progress) {
    progress.check();
    OpenImage open(path, progress);
    auto& wim = open.wim();
    ImageFile f{path, nameOf(wim.files()[0]), hasExtension(path, L".iso")};
    if (wim.files().size() > 1) f.inside += L" (" + std::to_wstring(wim.files().size()) + L" parts)";
    for (auto& file : f.iso ? std::vector{path} : wim.files()) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a)) throw Error(errorText("Cannot read", file, GetLastError()));
        f.size += (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
        if (file == path) f.written = (int64_t)((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime);
    }
    for (auto& i : wim.images()) {
        if (i.edition.empty() || same(i.edition, L"WindowsPE") || same(i.installation, L"WindowsPE")) continue;
        auto arch = i.arch == L"9" ? L"x64" : i.arch == L"0" ? L"x86" : i.arch == L"12" ? L"ARM64" : i.arch;
        f.editions.push_back({i.index, i.edition, wim.name(i.index), arch, i.language, i.build, i.spBuild});
        // One build number for several versions: images of 23H2 say 22621. All of a file are of one version
        auto& e = f.editions.back();
        if (const auto family = familyOf(e.build); family != 19041 && family != 22621) continue;
        if (auto twin = std::ranges::find_if(f.editions, [&](auto& t) { return t.build == e.build && t.spBuild == e.spBuild; }); twin->index != e.index) e.version = twin->version;
        else e.version = versionIn(wim, e.index, progress);
    }
    if (f.editions.empty()) throw NotWindows(utf8(nameOf(path)) + (wim.images().size() && wim.name(1) == kRepairImage ? " is a repair source made by this program, not a Windows image." : " holds no Windows edition. It may be for setup or recovery."));
    return f;
}

std::wstring displayVersion(uint32_t build) {
    static const std::pair<uint32_t, const wchar_t*> versions[] = {
        {10240, L"1507"}, {10586, L"1511"}, {14393, L"1607"}, {15063, L"1703"}, {16299, L"1709"}, {17134, L"1803"}, {17763, L"1809"}, {18362, L"1903"}, {18363, L"1909"},
        {19041, L"2004"}, {19042, L"20H2"}, {19043, L"21H1"}, {19044, L"21H2"}, {19045, L"22H2"}, {20348, L"21H2"},
        {22000, L"21H2"}, {22621, L"22H2"}, {22631, L"23H2"}, {26100, L"24H2"}, {26200, L"25H2"}, {26300, L"26H2"}, {28000, L"26H1"}};
    auto it = std::ranges::find(versions, build, [](auto& v) { return v.first; });
    return it == std::end(versions) ? L"" : it->second;
}

std::wstring windowsName(uint32_t build) { return build >= 22000 ? L"Windows 11" : build >= 10240 ? L"Windows 10" : L"Older Windows"; }

std::wstring shortEdition(const Edition& e) {
    if (e.id.starts_with(L"Professional")) return L"Pro" + e.id.substr(12);
    if (e.id.starts_with(L"Core")) return L"Home" + e.id.substr(4);
    return e.id;
}

std::wstring versionOf(const Edition& e) { return e.version.empty() ? displayVersion(e.build) : e.version; }
std::vector<std::wstring> catalogVersionsOf(const Edition& e) { return familyOf(e.build) == 19041 ? versionsOfFamily(19041) : std::vector{versionOf(e)}; }
bool withoutUpdates(const Edition& e) { return e.spBuild <= 1; }
std::wstring updatesFolder(const Edition& e) {
    auto arch = e.arch;
    std::ranges::transform(arch, arch.begin(), towlower);
    return (e.build >= 22000 ? L"11." : L"10.") + std::to_wstring(familyOf(e.build)) + L"." + arch;
}

std::wstring whyNotLoadable(const Edition& e) {
    if (e.arch != L"x64") return L"Only x64 images can be loaded";
    if (e.id.starts_with(L"Server")) return L"Windows Server is not supported";
    if (!e.build) return L"Its Windows version cannot be read";
    if (!supportedFamily(familyOf(e.build))) return L"This version of Windows is not supported";
    return L"";
}

}
