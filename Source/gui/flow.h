// The rules of the image workflow: what the pages show and what can be done. Needs no window, so the tests can check it
#pragma once
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <windows.h>
#include "catalog.h"
#include "components.h"
#include "details.h"
#include "images.h"
#include "jobs.h"
#include "tempstore.h"

namespace forge {

constexpr size_t kNone = (size_t)-1;

// ---- What is remembered ----
enum class VersionPart { None, Display };                 // in the name of the WIM
enum class DatePart { None, MonthYear, MonthDayYear };
struct Naming { std::wstring name = L"WinSxS"; VersionPart version = VersionPart::Display; bool edition = true; DatePart date = DatePart::MonthYear; bool operator==(const Naming&) const = default; };
enum class Target { Share, Folder, Usb };
struct Choices {
    std::wstring work, downloads, saveIn, proxy;          // proxy: "" for the one of Windows
    int keepDays = 30, downloadDays = 0;     // 0: never deleted by itself
    Naming naming;
    Target target = Target::Share; std::wstring share, folder;                 // where a WIM was copied to last
};
Choices loadChoices();
// The folder of the program's own at the top of the disk, if path is one of the default folders in it. Else "": folders that the user chose keep their rights
std::wstring ownFolderOf(const std::wstring& path);
// Keeps those of the paths that are default folders to this user: see guardFolder. Only for the light worker, before one of them is used
std::vector<std::wstring> guardOwn(const std::vector<std::wstring>& used, Progress&);
bool saveChoices(const Choices&);                         // false if they cannot be written
std::wstring settingsProblem(const Choices&);             // "" if the settings can be used
std::string loadList(const wchar_t* name);                // a file of the settings folder; "" if there is none. Throws Error if it cannot be read: then it must not be written either
void saveList(const wchar_t* name, std::string_view);     // it is either the old or the new one, whatever happens. Throws Error

std::wstring dateText(DatePart, const SYSTEMTIME&);       // "12-26", "12-23-26"
std::wstring windowsPart(const Edition&);                 // "Win11-26H2"
std::wstring wimName(const Naming&, const Edition&, const SYSTEMTIME&);        // "WinSxS_Win11-26H2_Pro_12-26.wim"
std::wstring nameProblem(const std::wstring& file);       // why Windows cannot have a file of this name; "" if it can
std::wstring folderProblem(const std::wstring& folder);   // the same for a folder with its whole path
std::wstring cleanFolder(std::wstring typed);             // without blanks and quotes around it, and without \ at the end

// ---- Home ----
enum class ReadState { Waiting, Ready, Gone, Failed, Foreign };                 // Foreign: there is no Windows in it
struct ImageRow {
    std::wstring path, dir;                               // dir: the folder it was added with; "" if it was added by itself
    ReadState state = ReadState::Waiting; std::wstring why;                    // why: it failed
    ImageFile file; bool open = false, fresh = false;     // fresh: added just now. If it is no Windows image, it goes again
};
struct Home { std::vector<ImageRow> images; std::set<std::wstring> closed; std::wstring filter, loaded; };       // closed: folders. loaded: key of the row of an edition

enum class RowKind { Windows, Version, Place, Folder, File, Inside, Edition };                  // Place: a folder that files were added from one by one
struct HomeRow {
    RowKind kind; int level = 0; std::wstring key, before, text, after, build, status, size, date;                // before, after: parts of the name in gray
    size_t image = kNone, edition = kNone; std::wstring folder; bool open = false, loaded = false, bad = false;
};
std::vector<HomeRow> homeRows(const Home&, const SYSTEMTIME& now);
struct Actions { bool load = false, rename = false, where = false, forget = false, remove = false; std::wstring whyNotLoad; };
Actions actionsOf(const Home&, const HomeRow*);           // for the selected row
std::vector<size_t> imagesOf(const Home&, const HomeRow&);                     // that Forget takes off the list
std::vector<std::wstring> addImages(Home&, const std::wstring& dir, const std::vector<std::wstring>& files);      // returns those that are to be read: new, or not read well before
std::string imagesText(const std::vector<ImageRow>&);     // images.txt
std::vector<ImageRow> imagesFrom(std::string_view text);
std::wstring renameProblem(const ImageRow&, const std::wstring& name);
std::wstring renamed(const std::wstring& path, std::wstring name);             // the new path; keeps the extension

std::wstring tempStatus(const TempFolder&, int keepDays, int days, const SYSTEMTIME& now);      // days: how old it is
bool isUpdatesFolder(const std::wstring& name);           // one that updatesFolder() can give
enum class LoadButton { Load, Unload, Cancel };
LoadButton loadButton(bool loaded, bool staging, bool own, bool any);          // own: what is loaded is the selected row, or its folder is. any: a row is selected
struct LoadQuestion { std::wstring main, more; bool choose = false, warn = false, keep = true; };             // choose: whether the folder of the edition that is loaded stays. keep: that is recommended. warn: the image is not a good one
// loaded, place: the edition that is loaded and its folder, or nullptr. whole: that folder is complete. Empty if there is nothing to ask: the folder is there, and nothing else has to go
std::optional<LoadQuestion> loadQuestion(const StagePlan&, const Edition& next, const Edition* loaded, const std::wstring& place, bool whole = true);
std::wstring buildOf(const Edition&);                     // "26300.10248"

// ---- Updates ----
struct UpdateRow { UpdateInfo info; int order = 0; };     // order: loadOrder()
struct Refused { std::wstring file, why; };
struct Peeked { std::vector<UpdateRow> good; std::vector<Refused> bad; };
struct Sorted { std::vector<UpdateInfo> have; std::vector<Refused> bad; size_t added = 0; };    // have: the image has them
Sorted addUpdates(std::vector<UpdateRow>& list, Peeked, const ImageDetails*, uint32_t family);  // details: none while they are not read yet
std::vector<UpdateInfo> takeOutInstalled(std::vector<UpdateRow>& list, const ImageDetails&, uint32_t family);
bool sameUpdate(const UpdateInfo&, const UpdateInfo&);   // the same file, or another one with the same package and version
struct KnownList { std::vector<UpdateRow> list; std::vector<UpdateInfo> in; };              // of a WinSxS that was loaded before in this session. in: what was known to be in its folder then
// What of a folder that was just loaded goes on the list, and what counts as in it from now on. before: nullptr if it was not loaded before.
// Only what was known to be in it, and is not on the list, was taken off by the user. gone: those without a file. Those that are accounted for are taken out
std::vector<UpdateInfo> updatesInFolder(std::vector<UpdateRow>& list, const KnownList* before, const std::vector<UpdateRow>& found, std::vector<UpdateInfo>& gone, const ImageDetails*, uint32_t family);
struct Message { std::wstring title, text; std::vector<std::wstring> lines; bool warning = true; };
std::vector<Message> messagesOf(const Sorted&);           // none if all were added
std::wstring lineOf(const UpdateInfo&);                   // "KB5143899 - 2026-12 Windows 11 Security Update"

std::wstring checkpointHint(const std::vector<UpdateRow>& list, const Edition&, bool inFolder);  // KB5043080 is missing, which the others build on; "" if not. inFolder: it is in the temporary folder

struct PackRow { std::wstring key, name, version, status; int level = 0; bool open = false; };  // key: of a group
std::vector<PackRow> packRows(const ImageDetails*, const std::set<std::wstring>& closed);

// ---- Download ----
enum class FileState { None, Unverified, Verified, Damaged };
struct PartOf { std::wstring kb; size_t files = 1; };     // an update, and how many files it is made of
struct OnDisk { std::wstring path; bool verified = false; std::vector<PartOf> of; };           // a file of the downloads folder. of: the updates that it is known to belong to, whatever its name
struct FoundRow {
    CatalogEntry entry; std::wstring title, version;
    bool installed = false, older = false, listed = false, ticked = false;     // older: than what the image has. PCs on its build need it all the same. listed: it is on the list of updates to add
    std::wstring coveredBy, path; FileState file = FileState::None; std::vector<std::wstring> more;           // path, more: its files, if all are there. coveredBy: number of the newest one, which replaces this one on a PC. Not in a WIM: a PC of this build is repaired with the files of this one
    bool can() const { return !installed && !listed; }
};
std::vector<FoundRow> foundRows(const std::vector<CatalogEntry>&, const Edition&, const ImageDetails*, const std::vector<UpdateRow>& list, const std::vector<OnDisk>&);       // without those for other versions of Windows. Ticked is the default
constexpr int kDefaultMonths = 6;
void tickDefault(std::vector<FoundRow>&);                 // all of the last months that are newer than the image and not on the list: each repairs the PCs of its own build
enum class Show { All, NotInstalled, Downloaded };
std::vector<size_t> shownRows(const std::vector<FoundRow>&, int months, Show, std::wstring text);              // months: from the newest that there is; 0 for all. A text looks through all, whatever the others say, also for a build such as 26100.9711
std::wstring checkedText(const std::vector<FoundRow>&, const std::vector<size_t>& shown);      // how many are ticked, how many of them shownRows() leaves out, and what is to be done for them
std::wstring emptyText(const std::vector<CatalogMonth>&, const std::vector<std::wstring>& versions);           // what the catalog may still have for these versions, though it gave nothing. "" if there is nothing to say
std::wstring goneText(const std::vector<CatalogMonth>&, const std::vector<std::wstring>& versions);            // the months that Microsoft has taken back
std::wstring clockText(const std::string& today, const std::vector<CatalogEntry>&, uint32_t family);           // the PC's date, "2026-12-26", is before that of the newest update: it is wrong. "" if not
std::wstring newWindowsText(const std::vector<std::wstring>& names);            // of findNewWindows()
std::wstring binText(size_t moved, size_t gone, const std::vector<std::wstring>& stay, bool stopped, const std::wstring& error);         // what became of files that were to go to the Recycle Bin. gone: for good
std::vector<std::wstring> supersededFiles(const std::vector<FoundRow>&);     // those that a newer one replaces, which is no preview. Never one that newer ones need, or that is on the list
std::vector<std::wstring> listedFiles(const std::vector<UpdateRow>& now, const std::map<std::wstring, KnownList>& others, const std::wstring& but);         // on the list, and on those of the other folders. but: whose list is now
std::vector<std::wstring> notListed(std::vector<std::wstring> files, const std::vector<UpdateRow>& list);      // the same file of the catalog can be in two folders, and KB5043080 on the list from anywhere

// ---- Apply ----
struct BuildOrder {
    std::wstring work, temp;                              // temp: the staged folder; "" if it has to be staged first
    std::wstring fresh;                                   // of temp "": the folder that is made anew, because an update was taken off the list. "": the one that planStage() finds
    ImageFile image; Edition edition;
    std::vector<UpdateInfo> updates; std::vector<TempFolder> old;
    std::wstring wim, downloads, unpack; int downloadDays = 0;                // unpack: where updates are unpacked, %TEMP%
    std::vector<std::wstring> in;                         // the update files that are in temp, as far as the window knows
    bool replace = false;                                 // the user has said that a file with the name of the WIM is replaced
};
enum class StepKind { Stage, Drop, Add, Check, Build, Verify };
struct Step { StepKind kind; size_t of = 0; std::wstring text, right; };
std::vector<Step> stepsOf(const BuildOrder&, uint64_t staged);                 // staged: size of the temporary folder, 0 if unknown
bool startsFresh(const std::vector<UpdateInfo>& in, const std::vector<UpdateRow>& list);      // an update that is in the folder was taken off the list
struct Need { std::wstring dir; uint64_t bytes = 0; };
std::vector<Need> spaceFor(const BuildOrder&, uint64_t staged);                // one for each disk: of the work folder, of the WIM, and of %TEMP%
std::vector<std::wstring> notesOf(const BuildOrder&, const std::vector<Need>&, const std::function<std::optional<uint64_t>(const std::wstring&)>& free);
std::wstring overall(size_t step, size_t steps, double part);                  // "46 %"
uint64_t spaceToStage(uint64_t store, uint64_t old);     // for WinSxS and the WIM on one disk. old: the folder that goes before, or is used as it is
int percentOf(size_t step, size_t steps, double part);
enum class Busy { None, Stage, Build, Copy, Download };
Question stopQuestion(Busy, bool closing);

// ---- Copy ----
std::wstring dismFor(const std::wstring& wim);
std::wstring targetProblem(Target, const std::wstring& typed);

// ---- Words ----
std::wstring mbText(uint64_t bytes);                      // "8,452", in MB
std::wstring dayText(const std::wstring& isoDate, const SYSTEMTIME& now);      // "9 Dec", "7 Jun 2025"
std::wstring whenText(int64_t fileTime, const SYSTEMTIME& now);                // local time: "9 Dec  9:36 AM", "Today  9:36 AM"
std::wstring dayOf(const std::wstring& when);              // the same without the hour
std::wstring lastedText(uint64_t milliseconds);           // "41 minutes"
std::wstring shortVersion(const std::wstring&);           // "26100.10248.1.23" -> "26100.10248"
bool isCatalogName(const std::wstring& file);             // ends with a checksum, as the catalog names its files
std::wstring fileOf(const std::wstring& path);
std::wstring folderOf(const std::wstring& path);

}
