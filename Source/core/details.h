// What an edition of an image has installed, and what an update file is, without loading either
#pragma once
#include <array>
#include <compare>
#include <string>
#include <vector>
#include "util.h"
#include "wim.h"

namespace forge {

enum class PackageState { Staged, Superseded, Installed, Other };
struct Installed { std::wstring name, kb, title, version; PackageState state = PackageState::Other; };   // name: "Package_for_RollupFix", version "26100.10248.1.23"
struct Feature { std::wstring name; std::wstring state; };                     // state: "Enabled", "Disabled" or "As Windows has it"
struct ImageDetails {
    bool readable = false;                                // false: the lists are empty because the image could not be read this way
    std::vector<Installed> updates, languages;            // by name, the newest first; staged and superseded ones too. kb is empty if the image does not tell it.
                                                          // Of a language: name "de-DE", title "German (Germany)"
    std::vector<Feature> features;
    std::wstring version;                                 // "23H2", as Windows itself says it; "" if it does not
};
std::wstring versionIn(Wim&, int index, Progress&);       // only that, which is quick. "" if it cannot be read
ImageDetails readDetails(Wim&, int index, Progress&);     // works in a folder of its own in %TEMP%, gone afterwards. Throws only Cancelled

struct UpdateInfo {
    std::wstring file, kb, title, date, version, package; // title "2026-12 Windows 11 Security Update", date "2026-12-09"
    uint64_t size = 0, unpack = 0; uint32_t ubr = 0;      // unpack: what it needs in %TEMP% while it is loaded. ubr: of a cumulative update of Windows, else 0
    bool dotnet = false, needed = true;                   // needed false: recovery or setup files, nothing for a repair source
};
UpdateInfo peekUpdate(const std::wstring& file, uint32_t family, Progress&);  // family: 26100, not 26200; 0 for any. Throws Error in words if it is no update for it
// What is loaded first is less: updates of Windows by the number of the servicing stack, then by their build, then those of .NET by their version, then what cannot be read
struct LoadKey { int kind = 3, stack = 0; uint32_t build = 0; std::array<uint32_t, 4> version{}; int kb = 0; auto operator<=>(const LoadKey&) const = default; };
LoadKey loadKey(const UpdateInfo&, int stack);            // stack: loadOrder() of its file
bool hasUpdate(const ImageDetails&, const UpdateInfo&, uint32_t family);       // installed in this version. An older one is not, whatever is newer: the image lacks its files, and PCs on its build need them. Never true for the checkpoint, which later ones build on

}
