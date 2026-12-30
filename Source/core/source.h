#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include "history.h"
#include "util.h"

namespace forge {

using FileMap = std::unordered_map<std::wstring, uint64_t, NoCaseHash, NoCaseEqual>;   // relative path -> size
struct UnknownFamily : Error { using Error::Error; };      // a source without ntdll, or with two families
struct MoveResult { uint64_t added = 0, replaced = 0, bytes = 0; };

FileMap filesUnder(const std::wstring& dir, const Progress* = nullptr);         // Progress: only for Cancel
void makeDirs(const std::wstring& dir);
void removeTree(const std::wstring& dir, bool wait = true);     // deletes a link inside, not what it points to. wait: tries again for a while what another program has open
// The same for a big folder: shows progress, and the entry named last goes last. point: fault point after each entry
void removeTree(const std::wstring& dir, Progress&, const wchar_t* point, std::wstring_view last = {});
std::vector<std::wstring> namesIn(const std::wstring& dir);             // none if there is no such folder

// The folder the user meant: normalised, WinSxS itself and trailing slashes dropped. Throws Error inside %windir%.
std::wstring rootFromChoice(std::wstring_view chosen);

class RepairSource {
public:
    static inline std::chrono::milliseconds lockPoll{5000};   // how long to wait between tries for the lock; tests shorten it
    static inline std::chrono::seconds moveFor{60};       // how long a move is tried again while a file is in use
    RepairSource(std::wstring root, Progress&);            // creates the folders, takes _running.lock, waiting if needed
    ~RepairSource();
    RepairSource(const RepairSource&) = delete;
    RepairSource& operator=(const RepairSource&) = delete;
    const std::wstring& root() const { return root_; }
    std::wstring winsxs() const;
    std::wstring staged() const;                           // <root>\_staging\Windows\WinSxS
    uint32_t family() const;                               // expected while empty. Throws UnknownFamily, or Error if it cannot be read
    uint32_t expected = 0;                                 // set it to let only an image of this family into an empty one
    FileMap inventory(const Progress* = nullptr) const;    // script Get-Have
    void newStaging(); void dropStaging(Progress* = nullptr);                 // dropStaging: a file in use may stay there, the next newStaging deletes it
    MoveResult moveStaged(const FileMap& files, const FileMap& have);   // script Move-Staged, 84-107
    History& history() { return history_; }
    std::string problem;                                   // why an earlier clean-up or start over could not be finished when this opened; empty if all is well
    bool undone = false;                                   // opening this undid an earlier clean-up
    bool resumed = false;                                  // opening this went on with an earlier clean-up or start over, so it may have changed the source
    std::function<void(const FileMap& have)> beforeMove;   // called by moveStaged, with what is there, before it changes anything. What it throws ends the load
    size_t unlisted = 0;                                   // loads that moved files into WinSxS, and whose row is not in builds.csv
    void requireReady() const;                             // call before any change: throws Error with problem, or while a new source waits in _new
private:
    void unlock();
    std::wstring root_;
    History history_;
    void* lock_ = nullptr;
};

}
