#include "details.h"
#include "components.h"
#include "images.h"
#include "loader.h"
#include "package.h"
#include "source.h"
#include "workfolder.h"
#include <windows.h>
#include <algorithm>
#include <climits>
#include <array>
#include <map>

namespace forge {

namespace {

const std::wstring kHive = L"\\Windows\\System32\\config\\SOFTWARE", kMums = L"\\Windows\\servicing\\Packages";
const wchar_t* const kPackages = L"Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\Packages";

// Windows' own reader for hives that are not in use. It needs no administrator rights, and RegLoadAppKey refuses this hive
struct OffReg {
    using Key = void*;
    DWORD(WINAPI* openHive)(PCWSTR, Key*);
    DWORD(WINAPI* closeHive)(Key);
    DWORD(WINAPI* openKey)(Key, PCWSTR, Key*);
    DWORD(WINAPI* closeKey)(Key);
    DWORD(WINAPI* enumKey)(Key, DWORD, PWSTR, DWORD*, PWSTR, DWORD*, FILETIME*);
    DWORD(WINAPI* enumValue)(Key, DWORD, PWSTR, DWORD*, DWORD*, BYTE*, DWORD*);
    DWORD(WINAPI* getValue)(Key, PCWSTR, PCWSTR, DWORD*, void*, DWORD*);
    OffReg() {
        HMODULE dll = LoadLibraryExW(L"offreg.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) throw Error("offreg.dll is missing");
        auto get = [&](auto& f, const char* name) { if (!(f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name))))) throw Error("offreg.dll is too old"); };
        get(openHive, "OROpenHive"); get(closeHive, "ORCloseHive"); get(openKey, "OROpenKey"); get(closeKey, "ORCloseKey");
        get(enumKey, "OREnumKey"); get(enumValue, "OREnumValue"); get(getValue, "ORGetValue");
    }
};

struct Closer { DWORD(WINAPI* close)(void*); void* key; ~Closer() { close(key); } };

// "26100.10248.1.23" as numbers
std::array<uint32_t, 4> numbers(const std::wstring& version) {
    std::array<uint32_t, 4> v{};
    const wchar_t* at = version.c_str();
    for (auto& n : v) {
        wchar_t* end;
        n = wcstoul(at, &end, 10);
        if (*end != L'.') break;
        at = end + 1;
    }
    return v;
}

bool isCumulative(const std::wstring& package) { return NoCaseEqual()(package, L"Package_for_RollupFix"); }
bool isDotNet(const std::wstring& package) { return package.starts_with(L"Package_for_DotNetRollup"); }
bool isStack(const std::wstring& package) { return package.starts_with(L"Package_for_ServicingStack"); }
bool isNetFx3(const std::wstring& package) { return FindStringOrdinal(FIND_FROMSTART, package.c_str(), -1, L"NetFx3", -1, TRUE) >= 0; }
bool isOnDemand(const std::wstring& package) { return isNetFx3(package) || FindStringOrdinal(FIND_FROMSTART, package.c_str(), -1, L"OnDemand", -1, TRUE) >= 0; }

std::wstring titleOf(const Mum& m, uint32_t build) {
    if (isNetFx3(m.name)) return L".NET Framework 3.5 (OnDemand)";
    auto what = isDotNet(m.name) ? L".NET Framework" : isStack(m.name) ? L"Servicing Stack" : windowsName(build);
    return m.date.substr(0, 7) + (m.date.empty() ? L"" : L" ") + what + L" " + (!m.type.empty() ? m.type : isCumulative(m.name) ? L"Cumulative Update" : L"Update");
}

std::wstring languageName(const std::wstring& tag) {
    wchar_t name[128];
    return GetLocaleInfoEx(tag.c_str(), LOCALE_SENGLISHDISPLAYNAME, name, (int)std::size(name)) ? name : tag;
}

// Windows leaves the .mum of a cumulative update out, but the registry says where it came from: ...\Windows11.0-KB5143579-x64\. The last KB counts
std::wstring kbIn(const std::wstring& location) {
    for (size_t at = location.size(); (at = at ? location.rfind(L"KB", at - 1) : location.npos) != location.npos;) {
        size_t end = at + 2;
        while (end < location.size() && location[end] >= L'0' && location[end] <= L'9') end++;
        if (end - at >= 8) return location.substr(at, end - at);
    }
    return L"";
}

struct Identity { std::wstring name, language, version; };                     // <name>~<token>~<arch>~<language>~<version>
Identity parseIdentity(const std::wstring& text) {
    std::vector<std::wstring> parts{L""};
    for (wchar_t c : text) if (c == L'~') parts.emplace_back(); else parts.back() += c;
    return parts.size() == 5 ? Identity{parts[0], parts[3], parts[4]} : Identity{};
}

const OffReg& offReg() { static const OffReg reg; return reg; }

// DisplayVersion came with 20H2, ReleaseId stayed at 2009 from then on
std::wstring versionFrom(OffReg::Key hive) {
    for (auto name : {L"DisplayVersion", L"ReleaseId"}) {
        wchar_t text[64] = L"";
        DWORD type = 0, size = sizeof text - sizeof(wchar_t);
        if (offReg().getValue(hive, L"Microsoft\\Windows NT\\CurrentVersion", name, &type, text, &size) || type != REG_SZ || !*text) continue;
        // It becomes a part of the names of files
        return std::ranges::all_of(std::wstring_view(text), [](wchar_t c) { return c < 128 && isalnum(c); }) ? text : L"";
    }
    return L"";
}

ImageDetails readAll(Wim& wim, int index, Progress& progress) {
    const auto& reg = offReg();
    WorkFolder work(true);
    // All in one go: a solid ESD is unpacked from the start for each
    std::vector<std::wstring> wanted{kHive};
    try {
        for (auto& e : wim.list(index, kMums)) if (!e.directory && e.path.starts_with(kMums + L"\\Package_for_") && e.path.ends_with(L".mum")) wanted.push_back(e.path);
    }
    catch (const Error&) {}                               // only KB numbers and titles are missing then
    wim.extract(index, wanted, work.path);

    auto must = [](DWORD error) { if (error) throw Error("The list of packages cannot be read (Windows error " + std::to_string(error) + ")"); };
    OffReg::Key hive, packages;
    must(reg.openHive((work.path + kHive).c_str(), &hive));
    Closer closeHive{reg.closeHive, hive};
    must(reg.openKey(hive, kPackages, &packages));
    Closer closePackages{reg.closeKey, packages};

    ImageDetails d;
    d.version = versionFrom(hive);
    uint32_t build = 0;
    for (auto& i : wim.images()) if (i.index == index) build = i.build;
    std::map<std::wstring, std::pair<std::array<uint32_t, 4>, DWORD>> features;                  // the state that the newest installed package gives
    for (DWORD i = 0;; i++) {
        progress.check();
        wchar_t name[256];
        DWORD length = (DWORD)std::size(name), state = 0, size = sizeof state, type = 0;
        if (DWORD error = reg.enumKey(packages, i, name, &length, nullptr, nullptr, nullptr); error == ERROR_NO_MORE_ITEMS) break;
        else must(error);
        auto id = parseIdentity(name);
        if (id.name.empty() || reg.getValue(packages, name, L"CurrentState", &type, &state, &size) || type != REG_DWORD) continue;
        auto kind = state == 112 ? PackageState::Installed : state == 64 ? PackageState::Staged : state == 80 ? PackageState::Superseded : PackageState::Other;
        if (id.name.starts_with(L"Package_for_")) {
            Mum mum{id.name};
            if (auto file = work.path + kMums + L"\\" + name + L".mum"; present(file)) {
                auto data = readFile(file);
                mum = readMum({reinterpret_cast<const char*>(data.data()), data.size()});
            }
            else if (id.name.starts_with(L"Package_for_KB")) mum.kb = id.name.substr(12);
            wchar_t location[1024] = L"";
            size = sizeof location - sizeof(wchar_t);     // it may come without a zero at the end
            if (mum.kb.empty() && !reg.getValue(packages, name, L"InstallLocation", &type, location, &size) && type == REG_SZ) mum.kb = kbIn(location);
            d.updates.push_back({id.name, mum.kb, titleOf(mum, build), id.version, kind});
        }
        else if (id.name == L"Microsoft-Windows-Client-LanguagePack-Package") d.languages.push_back({id.language, L"", languageName(id.language), id.version, kind});
        OffReg::Key updates = nullptr;
        if (kind != PackageState::Installed || reg.openKey(packages, (std::wstring(name) + L"\\Updates").c_str(), &updates)) continue;
        Closer closeUpdates{reg.closeKey, updates};
        for (DWORD n = 0;; n++) {
            DWORD nameSize = (DWORD)std::size(name), value = 0, valueSize = sizeof value;
            DWORD error = reg.enumValue(updates, n, name, &nameSize, &type, (BYTE*)&value, &valueSize);
            if (error == ERROR_NO_MORE_ITEMS) break;
            must(error);
            if (type != REG_DWORD) continue;
            auto& f = features[name];
            if (auto version = numbers(id.version); version >= f.first) f = {version, value};
        }
    }
    for (auto& [name, f] : features) d.features.push_back({name, f.second == 112 ? L"Enabled" : f.second == 255 ? L"As Windows has it" : L"Disabled"});
    for (auto* list : {&d.updates, &d.languages})         // by name, the newest first
        std::ranges::sort(*list, [](auto& a, auto& b) { return a.name != b.name ? a.name < b.name : numbers(a.version) > numbers(b.version); });
    d.readable = true;
    return d;
}

}

std::wstring versionIn(Wim& wim, int index, Progress& progress) {
    progress.check();
    try {
        WorkFolder work(true);
        wim.extract(index, {kHive}, work.path);
        OffReg::Key hive;
        if (offReg().openHive((work.path + kHive).c_str(), &hive)) return L"";
        Closer close{offReg().closeHive, hive};
        return versionFrom(hive);
    }
    catch (const std::exception& e) {
        if (progress.debug) progress.debug(L"The version of Windows in the image cannot be read: " + wide(e.what()));
        return L"";
    }
}

ImageDetails readDetails(Wim& wim, int index, Progress& progress) {
    try { return readAll(wim, index, progress); }
    catch (const std::exception& e) {
        if (progress.debug) progress.debug(L"What is installed in the image cannot be read: " + wide(e.what()));
        return {};
    }
}

UpdateInfo peekUpdate(const std::wstring& file, uint32_t family, Progress& progress) {
    progress.check();
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a)) throw Error(errorText("Cannot read", file, GetLastError()));
    WorkFolder work(true);
    auto packages = peekPackages(file, joinPath(work.path, L"p"), family, progress);
    auto& main = *mainOf(packages);
    UpdateInfo u;
    u.file = file;
    u.kb = main.kb;
    u.title = titleOf(main.mum, family);
    u.date = main.mum.date;
    u.version = main.mum.version;
    u.package = main.name;
    u.size = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    u.unpack = needsOf(file).work;
    u.ubr = isCumulative(main.name) ? numbers(u.version)[1] : 0;
    u.dotnet = isDotNet(main.name);
    u.needed = std::ranges::any_of(packages, &Package::needed);
    return u;
}

LoadKey loadKey(const UpdateInfo& u, int stack) {
    const int kb = _wtoi(u.kb.c_str() + std::min<size_t>(2, u.kb.size()));     // two .NET updates of a month can have the same version
    if (isOnDemand(u.package)) return {0, 0, 0, numbers(u.version), kb};       // base features (such as .NET 3.5) load first so monthly updates patch them
    if (u.dotnet) return {2, 0, 0, numbers(u.version), kb};
    if (stack == INT_MAX && u.ubr) stack = (int)u.ubr;    // the CABs of Windows 10 do not show the number of their stack, which is near that of the build
    if (isStack(u.package)) stack = (int)numbers(u.version)[1];                // a stack that comes alone
    return {stack == INT_MAX && u.package.empty() ? 3 : 1, stack, u.ubr, {}, kb};             // without a stack, such as the one that switches to 25H2: after the others
}

bool hasUpdate(const ImageDetails& image, const UpdateInfo& update, uint32_t family) {
    if (update.package.empty() || (isCumulative(update.package) && update.ubr == checkpointOfFamily(family))) return false;
    return std::ranges::any_of(image.updates, [&](auto& i) {
        return i.state == PackageState::Installed && NoCaseEqual()(i.name, update.package) && numbers(i.version) == numbers(update.version) && (i.kb.empty() || update.kb.empty() || NoCaseEqual()(i.kb, update.kb));
    });
}

}
