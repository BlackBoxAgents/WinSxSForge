#pragma once
#include <cstdint>
#include <string>
#include "source.h"
#include "util.h"

namespace forge {

inline constexpr const wchar_t* kRepairImage = L"WinSxSForge repair source";   // the name of the image in every WIM this program makes

// WinSxS.wim in the folder: the whole repair source as image 1 of one file, for DISM /Source:wim:...:1
// Old: the source has changed since. Unknown: this program did not make it, or it cannot be read
enum class WimState { None, UpToDate, Old, Unknown };
struct RepairWim { WimState state = WimState::None; std::wstring made; };  // made: "2026-12-22 12:24"
std::wstring repairWimPath(const std::wstring& root);
RepairWim repairWimOf(const std::wstring& root);          // never throws

// Full: from all files of WinSxS. Update: what was not written since is taken from the old one, which is not touched
enum class WimWay { Full, Update };
// Writes the new one beside the old one and checks it: all its data, and that it holds exactly the files of WinSxS. If it throws, nothing of it is left.
// Returns the way it was made: Full also if there was nothing to update, or updating did not work
WimWay buildRepairWim(RepairSource&, Progress&, WimWay = WimWay::Full);
// Puts it in the place of the old one. Returns false if that is in use: then this can be called again, or dropNewWim
bool placeRepairWim(const RepairSource&);
// All of WinSxS as image 1 of a WIM at any place. Written beside it, checked, then renamed; replaces a file of that name, if it may. If it throws, that one is as it was.
// If the old one cannot be replaced in the end, the new one gets another name. Returns its path
std::wstring buildWimTo(RepairSource&, const std::wstring& file, Progress&, bool replace = true, const std::wstring& description = L"");         // description: "" for its builds
void requireTarget(const std::wstring& file, uint64_t sourceBytes);            // before the long work: throws Error if the WIM of a source of that size cannot be put there. Makes the folder
void dropNewWim(const std::wstring& root);                // also what a crash left. Does nothing if it is in use: the next opening deletes it
uint64_t wimSpaceFor(uint64_t sourceBytes);               // the free space that is asked for before it begins
uint64_t wimUpdateSpaceFor(uint64_t oldWim, uint64_t newFiles, uint64_t sourceBytes);

}
