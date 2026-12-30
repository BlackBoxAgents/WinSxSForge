#pragma once
#include <string>
#include <vector>
#include "source.h"
#include "util.h"
#include "wim.h"

namespace forge {

struct Originals { size_t updated = 0, lost = 0; };       // updated: components in a newer version than the first release. lost: of these, the ones without an older version and without the files that lead back to it
bool fewOriginals(const Originals&);                      // so many are lost that updates would leave much out
struct StoreInfo { std::string mark; uint64_t bytes = 0; Originals originals; };           // mark: SHA-256 of all paths and sizes. Two images with the same one have the same WinSxS
StoreInfo storeOf(const Wim&, int index);                 // what addEdition would load. Only reads the list of files. Throws Error if it is of a Windows that is not supported

struct ImageInfo { uint32_t family = 0; std::vector<WimImage> images; };      // the Pro and Enterprise images
// What addImage would load from a WIM, ESD or ISO, without loading it. Refuses with its words what it would refuse; family: of the source, 0 if there is none
ImageInfo lookAtImage(const std::wstring& file, uint32_t family, Progress&);

void loadFiles(const std::vector<std::wstring>& files, RepairSource&, Progress&);   // sorts, loads each, throws one Error listing failures
void addImage(const std::wstring& image, const std::wstring& shownAs, RepairSource&, Progress&);
void addEdition(Wim&, int index, const std::wstring& shownAs, RepairSource&, Progress&);          // only this one, whatever edition it is
struct Needs { uint64_t work = 0, source = 0; };          // free space: work in %TEMP%, source in the repair source
Needs needsOf(const std::wstring& update);               // to add this file, about
void requireRoom(const std::wstring& work, const std::wstring& source, const Needs&);            // folders, which can be on one disk. Throws Error
void addPackage(const std::wstring& file, RepairSource&, Progress&);
// Script Add-Row: the line and the component list in the history, and the closing message
void recordLoad(const std::wstring& build, const std::wstring& edition, const MoveResult&, uint64_t skipped, const std::wstring& shownAs, const std::wstring& id,
                const std::vector<std::wstring>& components, RepairSource&, Progress&);
int loadOrder(const std::wstring& file);                  // script Get-LoadOrder: images 0, then updates by the number of their servicing stack, INT_MAX if they show none. See loadKey()

}
