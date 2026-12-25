#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace forge {

struct Version { std::array<uint32_t, 4> v; auto operator<=>(const Version&) const = default; };
struct Component { std::wstring arch, name, language; Version version; };   // arch is the part before the first '_'

std::optional<Component> parseComponent(std::wstring_view folder);          // regex of script line 50
std::wstring knownKey(std::wstring_view folder);          // lower case "arch_name_token|language", like the script's; "" if not a component
uint32_t familyOf(uint32_t build);                        // what its updates are made for: 26300 -> 26100, 22631 -> 22621, 19045 -> 19041; else the build itself
bool supportedFamily(uint32_t family);                    // 19041, 22621, and 26100 and all that come later
const std::vector<std::wstring>& versionsOfFamily(uint32_t family);         // as the catalog names them; empty if unknown
uint32_t ntdllFamily(const Component&);                   // <f> of amd64_microsoft-windows-ntdll_*_10.0.<f>.<n>_none_*, else 0
uint32_t checkpointOfFamily(uint32_t family);             // 26100 -> 1742, else 0
inline constexpr wchar_t kCheckpointKb[] = L"KB5043080";  // its update. The title in the catalog has no build number

}
