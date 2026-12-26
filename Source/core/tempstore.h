// Temporary WinSxS folders: <work>\11.26100.x64, one for each WinSxS, each a RepairSource with a marker file. Nothing without the marker is ever deleted
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "images.h"
#include "loader.h"
#include "source.h"

namespace forge {

struct TempFolder {
    std::wstring path, name, build, image;                // build "26300.10248"; image: the file it was made from
    uint64_t bytes = 0; int64_t used = 0;                 // bytes: what builds.csv says was added, to 0.01 GB. used: FILETIME of the last stage or build
    bool staged = false, wimMade = false;                 // staged: the edition is in completely, and its list can be read
    std::wstring id, store;                               // of the image, as in builds.csv; and StoreInfo::mark, "" up to version 0.04
    bool unread = false;                                  // its list is there, but cannot be read now: another program has it
};
std::vector<TempFolder> tempFolders(const std::wstring& work);                 // newest first; none if there is no such folder
int daysOld(const TempFolder&);
std::vector<TempFolder> oldTemps(const std::wstring& work, int days, const std::wstring& but);        // but: path of the one in use
void dropTemp(const std::wstring& work, const std::wstring& path, Progress&);  // for good. Throws Error if it is not one of ours, or in use, also by a RepairSource of this program

// Throws Error if dir is one of these folders or in one, or would be in comes; links are followed. What is saved there would be deleted with it
void requireNotTemporary(const std::wstring& dir, const std::wstring& comes = L"");

// What the user wants with the folders that are there. fresh: this one is made anew, because an update was taken off the list. but: this one is deleted first
struct StageWish { std::wstring fresh, but; };
struct StagePlan {
    std::wstring place;                                   // where it goes, or is already
    bool reuse = false;                                   // place is whole and holds the same WinSxS, so it is used on, with the updates in it
    std::vector<Row> updates;                             // these: edition is the KB number, source the file, which can be gone
    std::vector<Row> lost;                                // the updates in a folder at place that is not whole and is deleted first
    std::string store; uint64_t bytes = 0, goes = 0;      // bytes: of WinSxS in the image. goes: of what is left at place and is deleted first
    Originals originals;
};
// Which folder this edition gets. Looks at the image and at the folders, and changes nothing.
// A folder with the same WinSxS, whatever its name, image or edition. Else the first free one of 11.26100.x64, 11.26100.x64_26H2_Pro, 11.26100.x64_26H2_Pro_2 and so on.
// A folder that is whole and holds another WinSxS is never replaced, nor one that is not ours or in use
StagePlan planStage(const std::wstring& work, const ImageFile&, const Edition&, Progress&, const StageWish& = {});
// Does it, and returns the folder. but is deleted only after the image could be read. Throws Error if the folder that would be used is in use
std::unique_ptr<RepairSource> stageEdition(const std::wstring& work, const ImageFile&, const Edition&, Progress&, const StageWish& = {}, StagePlan* done = nullptr);
// For the description of a WIM: image file, edition, build, updates, and what was left out. No folders. program: "WinSxSForge 0.05"
std::wstring madeOf(RepairSource&, const ImageFile&, const Edition&, const std::wstring& program);
void markWimMade(RepairSource&, const std::wstring& wim);
// Files that were gone or had another size when an update came: the size that they should have, and the one that they had then, if any
using LostFiles = std::unordered_map<std::wstring, std::pair<uint64_t, std::optional<uint64_t>>, NoCaseHash, NoCaseEqual>;
// For RepairSource::beforeMove. The folder does not count as whole until markStaged. lost: for markStaged, else the list that it writes would take the loss for right
void markMoving(RepairSource&, const FileMap& have, LostFiles& lost);
// not whole: what is in it is not known, and it is not used again as it is. A Cancel is thrown when the folder is marked, but then only lost is on its list
void markStaged(RepairSource&, bool whole, const LostFiles& lost = {}, const Progress& = Progress());
// The list for a whole folder that has none, as after such a Cancel or from 0.05. Else nothing
void completeList(RepairSource&, const Progress&);
// What the lists of builds.csv say is there and is not, and which files are gone or have another size since the folder became whole: one line for each component, none if all is well
std::vector<std::wstring> checkStore(RepairSource&, Progress&);

}
