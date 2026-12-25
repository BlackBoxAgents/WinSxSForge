// What the window has its worker thread do. Needs no window: the questions go through ask, the rest through Progress
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "cleanup.h"
#include "loader.h"
#include "model.h"
#include "wimbuild.h"

namespace forge {

struct Question { std::wstring main, more; bool retry = false, goOn = false; };            // Yes or No; with retry: Retry or Cancel; with both: Retry, Continue or Stop
struct Answer {
    enum Kind { No, Yes, Retry } kind = No;               // No: also Cancel and Stop. Yes: also Continue
    Answer(bool yes) : kind(yes ? Yes : No) {}
    Answer(Kind k) : kind(k) {}
    explicit operator bool() const { return kind != No; }
};
using Ask = std::function<Answer(const Question&)>;

struct Opened {                                           // what a folder holds
    std::wstring folder, problem, familyProblem, listProblem;
    bool empty = true, oldStore = false, oldLists = false;
    uint32_t family = 0; std::vector<Row> rows; std::vector<uint32_t> levels;
    std::shared_ptr<const SourceIndex> index; uint64_t bytes = 0;          // index: none if it was not measured
    bool cleaned = false;                                 // opening it finished a clean-up that had begun
    std::optional<RepairWim> wim;                         // none until it was looked at
};
// Ends what an earlier run left unfinished, then measures. Creates nothing in a folder without a repair source. found: called before measuring, which takes longest.
// Cancelled while measuring: the rest is there all the same
Opened openFolder(const std::wstring& typed, Progress&, const std::function<void(const Opened&)>& found);
void afterOpen(Model&, const Opened&);                    // what can be chosen now. Call refresh() after it

struct Result {
    bool good = false; std::wstring main, more;
    bool reopen = true;                                   // the numbers shown may be old now
    std::wstring waiting;                                 // a new source is ready but could not be put in place: why nothing can be changed until then
    bool askDelete = false;                               // the last start over left the old source
    bool cleaned = false;                                 // the clean-up is over: what is left is what the user kept, and what was loaded since
    bool noWim = false;                                   // all else is as good says, but WinSxS.wim was not made
    std::optional<RepairWim> wim;                         // of runWim: what is there now
};
// wimBegins: called when only WinSxS.wim is left to make
Result runStart(const Order&, Progress&, const Ask&, const std::function<void()>& wimBegins = {});     // never throws Error or Cancelled: the result says it, and what is true of the source then
Result runWim(const std::wstring& folder, Progress&, const Ask&, WimWay);      // makes WinSxS.wim now. Never throws Error or Cancelled either
void afterStart(Model&, const Result&);                   // what pressing Start once more would do. Call refresh() after it, and then open the folder again
Question startOverQuestion(const Order&);
Question deleteQuestion(bool store);                      // store: WinSxS_old itself is there, not only its lists
// What runs. Read: only the catalog or an image, so nothing can be lost. Open may finish what an earlier run began. Wait: for the folder, before the old source is deleted
enum class Work { Read, Open, Add, Keep, StartOver, Wim, Wait, Delete };
Question closeQuestion(Work);                             // whether to stop this and close the window, and what is left then
Result deleteOldSource(const std::wstring& folder, Progress&, const std::function<void()>& begins = {});     // begins: called when the waiting is over and nothing can stop it any more

std::optional<uint64_t> freeSpace(const std::wstring& dir);                 // on its disk; none if Windows does not tell. dir need not exist

}
