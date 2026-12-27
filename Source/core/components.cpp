#include "components.h"
#include <algorithm>
#include <regex>

namespace forge {

namespace {
// name, version, language, then the 16 hex digit hash
const std::wregex& componentRegex() {
    static const std::wregex re(LR"(^(.+)_(\d+)\.(\d+)\.(\d+)\.(\d+)_([^_]+)_[0-9a-f]{16}$)", std::regex::icase);
    return re;
}
std::wstring lower(std::wstring s) { std::ranges::transform(s, s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); }); return s; }
}

std::optional<Component> parseComponent(std::wstring_view folder) {
    if (folder.size() > 1000) return std::nullopt;        // std::regex runs out of stack on very long text, as in a damaged file
    std::wstring s(folder);
    std::wsmatch m;
    if (!std::regex_match(s, m, componentRegex())) return std::nullopt;
    std::wstring full = m[1];
    auto us = full.find(L'_');
    if (us == std::wstring::npos) return std::nullopt;
    Component c{full.substr(0, us), full.substr(us + 1), m[6], {}};
    try { for (int i = 0; i < 4; i++) c.version.v[i] = (uint32_t)std::stoul(m[2 + i]); }
    catch (const std::out_of_range&) { return std::nullopt; }
    return c;
}

std::wstring knownKey(std::wstring_view folder) {
    std::wstring s(folder);
    std::wsmatch m;
    if (!std::regex_match(s, m, componentRegex())) return L"";
    return lower(m[1].str() + L"|" + m[6].str());
}

// 19041 = all of Windows 10 since 2004; 22621 = 22H2, 23H2; 26100 = 24H2, 25H2, 26H2; 28000 = 26H1
uint32_t familyOf(uint32_t build) {
    if (build >= 19041 && build <= 19045) return 19041;
    if (build >= 22621 && build < 23000) return 22621;
    return build >= 26100 && build < 28000 ? 26100 : build;
}
bool supportedFamily(uint32_t family) { return family == 19041 || family == 22621 || family >= 26100; }

const std::vector<std::wstring>& versionsOfFamily(uint32_t family) {
    static const std::vector<std::wstring> f26100{L"24H2", L"25H2", L"26H2"}, f28000{L"26H1"}, f22621{L"22H2", L"23H2"}, f19041{L"2004", L"20H2", L"21H1", L"21H2", L"22H2"}, none;
    return family == 22621 ? f22621 : family == 19041 ? f19041 : family == 26100 ? f26100 : family == 28000 ? f28000 : none;
}

uint32_t ntdllFamily(const Component& c) {
    bool ntdll = lower(c.arch) == L"amd64" && lower(c.name).starts_with(L"microsoft-windows-ntdll_") && lower(c.language) == L"none";
    return ntdll && c.version.v[0] == 10 && c.version.v[1] == 0 ? c.version.v[2] : 0;
}

uint32_t checkpointOfFamily(uint32_t family) { return family == 26100 ? 1742 : 0; }   // KB5043080

}
