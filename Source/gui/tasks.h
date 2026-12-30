// What the pages have the worker threads do. Needs no window: the questions go through ask, the rest through Progress
#pragma once
#include <functional>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "download.h"
#include "flow.h"

namespace forge {

// The state of one file of the list, whatever happens to it. Throws only Cancelled
ImageRow readRow(ImageRow, Progress&);
ImageDetails detailsOf(const ImageFile&, const Edition&, Progress&);           // throws only Cancelled
// reused: the folder was there with the same WinSxS. in: the updates in it, for the list. gone: those whose file is not there any more, or cannot be read. They stay in the folder
struct Staged { std::wstring path; uint64_t bytes = 0; bool reused = false; std::vector<UpdateRow> in; std::vector<UpdateInfo> gone, lost; };          // lost: were in a folder that was not whole and is made anew
Staged runStage(const std::wstring& work, const ImageFile&, const Edition&, Progress&, const StageWish& = {});
Peeked peekAll(const std::vector<std::wstring>& files, uint32_t family, Progress&);
struct UpdatesUnder { std::vector<std::wstring> files, unread; };              // unread: folders that could not be read
UpdatesUnder updatesUnder(const std::wstring& dir, Progress&);                 // .msu and .cab, with subfolders. Throws Error if dir itself cannot be read

enum class StepState { Running, Done, Failed };
struct BuildResult {
    enum class End { Made, Stopped, Failed } end = End::Failed;
    std::wstring main; std::vector<std::wstring> remarks; // main: what is true now. remarks: what was left out, what else did not work, and which downloads were deleted
    std::wstring temp; uint64_t staged = 0; bool checkpoint = false;           // the folder, "" if it is not staged; its size; KB5043080 is in it
    std::vector<std::wstring> in;                         // the update files that are in it, without those that are neither there nor on the list any more
    std::wstring wim; uint64_t bytes = 0, milliseconds = 0;
};
// at: which of stepsOf() begins or has ended. Never throws Error or Cancelled: the result says it
BuildResult runBuild(const BuildOrder&, Progress&, const Ask&, const std::function<void(size_t, StepState)>& at);

struct Copied { std::wstring file; bool refused = false; std::wstring list, remark; std::vector<std::wstring> retired; std::wstring script; };      // refused: the user wants to keep the one that is there. list: the copy of the list of patches. retired: older same-branch WIMs removed after copy. script: Repair-OfflineWinPE.ps1 if written
Copied runCopy(const std::wstring& wim, const std::wstring& dir, Progress&, const Ask&, bool list = false, const std::function<void()>& still = {}, bool retire = false, bool winpeScript = false, const std::function<bool(const std::wstring&)>& bin = {});          // list: the list of patches too. retire: after a question of its own, removes the WIMs of this program there that are older, of the same Windows, edition and image build, and have no update that the new one lacks. bin: puts a file into the Recycle Bin, or throws Cancelled if it stays; used where the disk has one. winpeScript: write Repair-OfflineWinPE.ps1 beside the WIM
void renameImage(const std::wstring& from, const std::wstring& to);            // never replaces anything

// The settings folder has a list of the updates that this program has downloaded, with the time when each was used last. mine: it has downloaded them just now.
// The others are the user's own, and are never on it. Never throws
void noteUpdates(const std::vector<std::wstring>& files, bool mine, Progress&);
void noteCheckpoint(const std::wstring& fileName, Progress&);                 // remembers prerequisite checkpoint files returned by Microsoft's catalog
std::vector<std::wstring> sxsNetFx3In(const std::wstring& dir);               // neutral/en-US NetFx3 OnDemand CABs in a sources\sxs folder
std::vector<std::wstring> extractIsoNetFx3(const std::wstring& isoPath, const std::wstring& destDir, Progress&);
// Those of the list that are in dir or in a folder that updatesFolder names, and were not used for so many days. For good. Never one of keep. Returns their names
std::vector<std::wstring> dropDownloads(const std::wstring& dir, int days, const std::vector<std::wstring>& keep, Progress&);

// Where new downloads go, and the folder around it: up to 0.02 the files were in there. They stay, and are used
struct Downloads { std::wstring dir, root; Downloads(std::wstring d, std::wstring r = L"") : dir(std::move(d)), root(std::move(r)) {} };
// The updates in both, without subfolders. The settings folder has a list of those that were verified, with the size and the time that they had
std::vector<OnDisk> downloadsIn(const Downloads&);
// hash: that of the catalog. of: an update that the file belongs to, besides those that are known; without a number there is none. Never throws: without it, the file is read once more
void noteVerified(const std::wstring& file, bool good, Progress&, const PartOf& of = {}, const std::string& hash = "");
std::vector<std::wstring> filesInFolders(const std::wstring& work, Progress&); // what the temporary folders were made of, also those of an earlier run. Never throws: a list that cannot be read is left out, and logged
std::vector<std::wstring> duplicatesIn(const Downloads&, const std::vector<std::wstring>& keep, Progress&);      // whose content another file there has too. One stays, and each of keep

// ---- Several updates at the same time ----
enum class Stage { Waiting, Retrying, Downloading, Verifying, Done, Failed, Stopped };
struct RowProgress { Stage stage = Stage::Waiting; uint64_t done = 0, total = 0, speed = 0; std::wstring why; };           // speed: bytes in a second, 0 if unknown
std::pair<std::wstring, std::wstring> barText(const RowProgress&);              // at the left and at the right of its bar
class Board {                                             // what the threads write, and the window reads ten times a second
public:
    void set(const std::wstring& kb, RowProgress p) { std::lock_guard l(lock_); rows_[kb] = std::move(p); }
    std::map<std::wstring, RowProgress> all() const { std::lock_guard l(lock_); return rows_; }
private:
    mutable std::mutex lock_;
    std::map<std::wstring, RowProgress> rows_;
};
class Speed {                                             // over the last 3 seconds
public:
    uint64_t at(uint64_t milliseconds, uint64_t bytes);
private:
    std::deque<std::pair<uint64_t, uint64_t>> seen_;
};
struct Wanted { CatalogEntry entry; std::wstring path; bool damaged = false; std::vector<std::wstring> more; };             // path: the file that is there already, whatever its name; "" if there is none. more: if it has several. damaged: one is known to be
struct Fetched { std::vector<std::wstring> files; std::wstring why; bool damaged = false; };       // why: it did not work
enum class Fetch { Get, Check };                          // Get: downloads what is not there or damaged, also files that the update needs. Check: only reads the files that are there, and deletes nothing. Those that are good are in Fetched::files, also one that the update had before the catalog changed it
struct Downloader { std::function<std::vector<CatalogFile>(const CatalogEntry&, Progress&)> files; std::function<std::wstring(const CatalogFile&, const std::wstring& dir, Progress&)> get; };
// Three at a time. One that fails does not stop the others. Throws Cancelled, and Error if there is not enough space
std::vector<Fetched> fetchRows(const std::vector<Wanted>&, const Downloads&, Fetch, Board&, Progress&, const Downloader& = {filesOf, download});

struct WimFile { std::wstring path; uint64_t bytes = 0; int64_t written = 0; };
std::vector<WimFile> wimsIn(const std::wstring& dir);     // newest first; none if it cannot be read
std::wstring whatIsIn(const std::wstring& wim, Progress&); // what a WIM of this program says it is made of; "" if it is another one, or cannot be read
void requireDrive(const std::wstring& root, uint32_t serial);                  // Throws Error if another drive has this letter now
std::vector<Drive> usbDrives();                           // sticks, and disks on a USB cable
std::wstring textOf(const Drive&);                        // "F:  REPAIR (58 GB, 51 GB free)"

}
