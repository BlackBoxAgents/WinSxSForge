// The rules of the window: what can be chosen, what counts as loaded, and the texts. Needs no window, so the tests can check it
#pragma once
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "catalog.h"
#include "history.h"
#include "wimbuild.h"

namespace forge {

enum class Mode { AddOnly, KeepBuilds, StartOver };

struct PatchRow {                                         // from the catalog (entry), from disk (localFile), or needed by the ticked ones
    CatalogEntry entry{}; std::vector<CatalogFile> files; std::wstring localFile, loadedOn;
    bool ticked = false, needed = false;                  // ticked: what counts, as refresh() works it out from the next three
    std::optional<bool> byHand;                           // what the user chose. No change of mode, image or search loses it
    bool automatic = false;                               // what the rules say: it is new for the source, or for the image to start from
    bool certain = false, onDisk = false, otherWindows = false;                // not ticked because: the hash says it is loaded; the same patch was added from disk; it is for another Windows
    bool again = false;                                   // loaded, but files were left out, and adding it again may complete them
};

struct Model {
    std::wstring folder, downloadDir, image;              // downloadDir: "" for Patches in the folder
    uint32_t family = 0; bool empty = true, busy = false; // family: of the source
    Mode mode = Mode::AddOnly; std::set<uint32_t> ticked; std::vector<uint32_t> levels; std::vector<PatchRow> patches;
    std::vector<Row> rows, seen;                          // of builds.csv; seen: all that this source has had since it was opened
    uint32_t imageFamily = 0, imageLevel = 0;
    bool unopened = false;                                // the folder field shows another folder than the one looked at
    bool measured = false, measuring = false; uint64_t bytes = 0;
    std::wstring problem, familyProblem, listProblem;     // why nothing can be changed; why the family is unknown; why builds.csv cannot be read
    bool oldStore = false, oldLists = false;              // WinSxS_old; builds_old.csv or builds_old
    std::set<std::wstring> unwanted;                      // files of needed patches that the user has unticked
    std::wstring tickedFor;                               // what the automatic ticks were made for: this source, or this image
    std::optional<uint64_t> free;                         // on the disk of the downloads, as last read
    bool startedOver = false;                             // and the folder was not opened again yet
    bool wimAfter = false;                                // make WinSxS.wim after each Start
    WimWay wimWay = WimWay::Full;                         // how it is made, then and with the button
    std::optional<RepairWim> wim;                         // what is there; none while it is not known
};

// Which controls are enabled, and why not. why: the reason Start is not
struct View { bool addOnly = false, keep = false, startOver = false, start = false, month = false, deleteOld = false, wim = false; std::wstring why, whyKeep, whyStartOver, whyMonth; };
View viewOf(const Model&);
Mode modeOf(const Model&);                                // an empty folder can only be started from an image
uint32_t searchFamily(const Model&);                      // of the source, or of the chosen image while there is none; else 0

// What a source has changed to: works out again which rows are loaded, and which others the ticked ones need. Call after any change of the model
void refresh(Model&);
void tick(Model&, size_t row, bool);                      // by the user. Call refresh() after it
void rowsRead(Model&, std::vector<Row>, bool otherSource = false);         // of builds.csv: what has just been loaded loses its tick. otherSource: a start over took place, or there is none any more
void allLoaded(Model&);                                   // Start did all that was ticked
void cleanedUp(Model&);                                   // the builds that were unticked are gone. If one is there again, it was loaded since, so it is ticked; and there is nothing more to clean up
void forgetImage(Model&);
void otherFolder(Model&);                                 // nothing is known about the folder to be opened, and what was ticked by hand was not meant for it
std::wstring untickWaiting(Model&);                       // the patches whose files cannot be asked for; returns their numbers
void addFound(Model&, std::vector<CatalogEntry>);         // replaces what an earlier search found, but not what is ticked. Ticks what is new for the source
void addLocal(Model&, const std::vector<std::wstring>& files);
void applyFiles(Model&, size_t row, std::vector<CatalogFile>);             // what the catalog says the patch of this row consists of
bool waitsForFiles(const PatchRow&);                      // ticked, but the catalog has not told its files yet

struct Order {                                            // what Start does, as it was chosen when Start was pressed
    std::wstring folder, downloadDir, image; Mode mode = Mode::AddOnly; bool empty = false;
    std::set<uint32_t> keep; std::vector<CatalogFile> downloads; std::vector<std::wstring> files; bool wim = false; WimWay wimWay = WimWay::Full;
    std::vector<std::wstring> back;                       // "KB5132061 (build 9974)": ticked although its build shall go
};
Order orderOf(const Model&);

std::wstring downloadDirOf(const Model&);
std::wstring downloadText(const Model&);                  // how much Start would download at most; "" for nothing
std::vector<std::wstring> namesOf(const Order&);          // of what would be loaded: KB numbers, or the names of files without one
std::wstring dismCommand(const std::wstring& folder);
std::wstring dismWimCommand(const std::wstring& folder);  // the same with WinSxS.wim
std::wstring dismUsbCommand(bool wim);                    // finds the letter of the drive by itself; the source is at its top. For the prompt and for PowerShell
std::wstring shareFrom(const std::wstring& typed);        // the folder as PCs reach it; "" for nothing; throws Error if it is no share
bool hasWim(const Model&);                                // one of this program, also if it is older than the source
std::wstring wimText(const Model&);                       // how WinSxS.wim stands; "" if there can be none
std::wstring sizeText(uint64_t bytes);                    // "43 GB", "5.1 GB", "12 MB"
std::wstring describe(const Model&);                      // the line below the folder
std::wstring titleOf(const PatchRow&);
std::wstring stateOf(const PatchRow&);
std::wstring stepText(const std::wstring& what, uint64_t done, uint64_t total);     // of Progress::step, in words
std::wstring forWindow(std::wstring text);                // a text of core without what is meant for the console

// settings.ini and log.txt are in here; "" if Windows does not tell. Any character can be in a value
std::wstring settingsDir();
std::wstring loadSetting(const wchar_t* name);
bool saveSetting(const wchar_t* name, const std::wstring& value);

}
