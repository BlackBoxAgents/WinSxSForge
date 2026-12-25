// Clean up by starting over, and recovery when a folder is opened. The rules are in the design, "Clean up: start over from an ISO or WIM"
#include "startover.h"
#include "cleanup.h"
#include "loader.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <ranges>

namespace fs = std::filesystem;

namespace forge {

namespace {

const struct Part { const wchar_t *name, *old; } kParts[] = {{L"WinSxS", L"WinSxS_old"}, {L"builds.csv", L"builds_old.csv"}, {L"builds", L"builds_old"}};

std::wstring newDir(const std::wstring& root) { return joinPath(root, L"_new"); }
std::wstring completeFile(const std::wstring& root) { return joinPath(newDir(root), L"complete"); }          // holds the text about patches that failed
// What complete is called from before the first rename until after the last. While it is there, a part that is not in _new is one that has been moved in
std::wstring swappingFile(const std::wstring& root) { return joinPath(newDir(root), L"swapping"); }

// No WinSxS in this folder, or an empty one: the script makes that before it waits for the lock
bool storeMissing(const std::wstring& dir) {
    auto store = joinPath(dir, L"WinSxS");
    std::error_code ec;
    return !present(store) || fs::is_empty(longPath(store), ec);
}

// Whoever follows this must not end up with a WinSxS and the lists, or the clean-up, of another one
[[noreturn]] void storeLost(const std::wstring& root) {
    std::string all, notOld, renames;                     // names that are there
    auto add = [&](std::string& list, const wchar_t* name) { if (present(joinPath(root, name))) list += (list.empty() ? "" : ", ") + utf8(name); };
    for (auto& p : kParts) {
        add(all, p.name); add(all, p.old);
        // Without its old name, a list has not been renamed yet, so it is the one of WinSxS_old
        if (!present(joinPath(root, p.old))) continue;
        add(notOld, p.name);
        renames += (renames.empty() ? "" : ", ") + utf8(p.old) + " to " + utf8(p.name);
    }
    for (auto name : {L"_new", L"_removed"}) add(all, name), add(notOld, name);
    auto text = utf8(joinPath(root, L"WinSxS")) + " is missing or empty, so nothing more was moved or deleted. ", begin = "move these somewhere else: " + all + ". Then open this folder again.";
    if (!present(joinPath(root, L"WinSxS_old"))) throw Error(text + "Put it back. If it is lost, " + begin);
    throw Error(text + "The source from before the last start over is still there. To use it again, " + (notOld.empty() ? "" : "move these somewhere else: " + notOld + ". Then ") + "rename " + renames +
                ". Or, to begin with an empty source, " + begin);
}

void requireOldIsSpare(const std::wstring& root) { if (present(joinPath(root, L"WinSxS_old")) && storeMissing(root)) storeLost(root); }

void requireNoOld(const std::wstring& root) {
    requireOldIsSpare(root);
    // Without WinSxS_old, lists that are left may be the right ones of the present source
    const char* advice = present(joinPath(root, L"WinSxS_old")) ? "Delete it first." : "Move it somewhere else first.";
    for (auto& p : kParts) if (auto old = joinPath(root, p.old); present(old)) throw Error(utf8(old) + " is left from an earlier start over. " + advice);
}

void requireNoCleanUp(const std::wstring& root) {
    if (present(joinPath(root, L"_removed"))) throw Error("An earlier clean-up of " + utf8(root) + " has not finished. Open this folder again to finish it.");
}

void requireNoOld(const RepairSource& source) {
    if (auto advice = oldMayBeGood(source); !advice.empty()) throw Error(advice);
    requireNoOld(source.root());
}

bool canSwap(const std::wstring& root) {
    auto fresh = newDir(root);
    if (isLink(fresh)) return false;                      // not made by this program
    return present(swappingFile(root)) || (present(completeFile(root)) && !storeMissing(fresh) && present(joinPath(fresh, L"builds.csv")));
}

// One rename of a swap. Returns the Windows error, 0 if done
DWORD moveOver(const std::wstring& from, const std::wstring& to) {
    DWORD error = moveFile(from, to, MOVEFILE_WRITE_THROUGH);
    // Maybe the empty WinSxS of the script is in the way. RemoveDirectory deletes empty folders only
    if (error == ERROR_ALREADY_EXISTS && !isLink(to) && RemoveDirectoryW(longPath(to).c_str())) error = moveFile(from, to, MOVEFILE_WRITE_THROUGH);
    return error;
}

// Undoes the renames of a swap, the last one first. Returns false if that is not possible: then the swap can only be completed
bool putOldBack(const std::wstring& root) {
    auto missing = [&](const wchar_t* name) { return !present(joinPath(root, name)); };
    if (missing(L"WinSxS_old") && (missing(L"_new\\WinSxS") || missing(L"WinSxS"))) return false;       // the old one was deleted in the meantime
    auto move = [&](const std::wstring& from, const std::wstring& to) {
        if (moveOver(from, to)) return false;
        faultPoint(L"swap-back");
        return true;
    };
    for (auto& p : std::views::reverse(kParts)) {
        auto here = joinPath(root, p.name), old = joinPath(root, p.old), fresh = joinPath(newDir(root), p.name);
        if (!present(fresh) && present(here) && !move(here, fresh)) return false;
        if (present(old) && !move(old, here)) return false;                   // also if something else is there
    }
    return !moveFile(swappingFile(root), completeFile(root), MOVEFILE_WRITE_THROUGH);
}

// If the new WinSxS was lost during the swap, the old source goes back, and _new is no longer complete
void undoIfLost(const std::wstring& root) {
    auto fresh = joinPath(newDir(root), L"WinSxS");
    if (isLink(newDir(root)) || !present(swappingFile(root)) || !storeMissing(newDir(root)) || (!present(fresh) && !storeMissing(root))) return;
    if (storeMissing(root) && !present(joinPath(root, L"WinSxS_old"))) storeLost(root);
    if (!storeMissing(root) && present(joinPath(root, L"WinSxS_old")))
        throw Error(utf8(joinPath(root, L"WinSxS")) + " is there, but it was not when the old source was to go back to that place. Move it somewhere else, then open this folder again: the old source then goes back by itself.");
    makeDirs(fresh);                                      // an empty one there means lost, also if this is interrupted after the old WinSxS is back
    if (!putOldBack(root))
        throw Error(utf8(joinPath(root, L"WinSxS")) + " is missing, and WinSxS_old cannot take its place yet, maybe because a file in it is in use. Do not rename it yourself; open this folder again later.");
}

// Puts the new source in place, from wherever it stopped. Returns "" if that worked, or the text for the user if a file is in use
std::string swap(const std::wstring& root, Progress& progress) {
    if (!present(swappingFile(root))) {
        requireNoOld(root);
        makeDirs(joinPath(newDir(root), L"builds"));
        if (DWORD error = moveFile(completeFile(root), swappingFile(root), MOVEFILE_WRITE_THROUGH)) throw Error(errorText("Cannot rename", completeFile(root), error) + ". Nothing was changed.");
        faultPoint(L"swap-started");
    }
    for (size_t i = 0; i < std::size(kParts); i++) {
        auto here = joinPath(root, kParts[i].name), old = joinPath(root, kParts[i].old), fresh = joinPath(newDir(root), kParts[i].name);
        if (!present(fresh)) continue;
        auto move = [&](const std::wstring& from, const std::wstring& to, const wchar_t* point) {
            DWORD error = moveOver(from, to);
            if (!error) faultPoint((point + std::to_wstring(i + 1)).c_str());
            return error;
        };
        // A list that the old source does not have gets an empty one, so that storeLost can tell whose list is in place
        if (i && !present(here) && !present(old)) i == 1 ? writeFile(old, {}) : makeDirs(old);
        auto* from = &here;
        DWORD error = present(here) && !present(old) ? move(here, old, L"swap-old-") : 0;
        if (!error) error = move(*(from = &fresh), here, L"swap-new-");
        if (!error) continue;
        auto text = errorText("Cannot rename", *from, error) + ". ";
        if (error == ERROR_ALREADY_EXISTS) throw Error(text + utf8(here) + " was made while the new source was being put in place. Move it somewhere else, then open this folder again.");
        if (isInUse(error)) text += "A file in it is in use, maybe by a PC that repairs from it. Try again later; the new source is kept in _new until then. ";
        text += putOldBack(root) ? "The old repair source is still in place and complete." : "Putting the new source in place is not finished.";
        if (!isInUse(error)) throw Error(text);
        return text;
    }
    try { removeTree(newDir(root), progress, L"new-deleting", L"swapping"); }
    catch (const Error& e) { throw Error("The new source is in place, but not all of _new could be deleted. " + std::string(e.what()) + "."); }
    if (progress.log) progress.log(L"The new source is in place. The old one is now " + joinPath(root, L"WinSxS_old"));
    return "";
}

}

std::wstring buildFresh(RepairSource& source, const StartOver& what, Progress& progress) {
    auto& root = source.root();
    source.requireReady();
    requireNoCleanUp(root);
    requireNoOld(source);
    uint32_t family = 0;
    try { family = source.family(); } catch (const UnknownFamily&) {}         // a damaged source, and this replaces it
    std::string failed;
    try {
        {
            RepairSource fresh(newDir(root), progress);
            fresh.expected = family;
            loadFiles({what.image}, fresh, progress);
            try { loadFiles(what.patches, fresh, progress); }
            catch (const Error& e) { failed = e.what(); }
            fresh.dropStaging();
        }                                                 // now its lock file is gone too. If one of them stays, it is never moved out of _new
        faultPoint(L"fresh-loaded");
        progress.check();                                 // the last chance to cancel
        auto writing = joinPath(newDir(root), L"complete.tmp");
        writeFlushed(writing, failed);
        if (DWORD error = moveFile(writing, completeFile(root), MOVEFILE_WRITE_THROUGH)) throw Error(errorText("Cannot rename", writing, error) + ".");
    }
    catch (...) {
        try { removeTree(newDir(root), progress, L"new-deleting"); } catch (...) {} // the first error says more; the next opening deletes the rest
        throw;
    }
    faultPoint(L"fresh-ready");
    return wide(failed);
}

SwapResult swapIn(RepairSource& source, Progress& progress) {
    requireNoCleanUp(source.root());
    undoIfLost(source.root());
    if (!canSwap(source.root())) throw Error("There is no finished new source in " + utf8(newDir(source.root())) + ".");
    auto inUse = swap(source.root(), progress);
    if (!inUse.empty()) {
        if (progress.warn) progress.warn(wide(inUse));
        return swapOf(source.root()) == Swap::Halfway ? SwapResult::Halfway : SwapResult::InUse;
    }
    source.problem.clear();                               // if there was one, it was this swap
    return SwapResult::Done;
}

Swap swapOf(const std::wstring& root) {
    if (!present(swappingFile(root))) return present(completeFile(root)) ? Swap::Ready : Swap::None;
    return std::ranges::any_of(kParts, [&](auto& p) { return present(joinPath(newDir(root), p.name)); }) ? Swap::Halfway : Swap::Placed;
}

std::string oldMayBeGood(const RepairSource& source) {
    auto& root = source.root();
    if (!present(joinPath(root, L"WinSxS_old"))) return "";
    std::string wrong = "There is no Windows repair source in " + utf8(source.winsxs()) + ".", move, rename;
    try { if (source.family()) return ""; } catch (const UnknownFamily& e) { wrong = e.what(); }
    for (auto& p : kParts) {                              // all that is not old is of the damaged one
        if (present(joinPath(root, p.name))) move += (move.empty() ? "" : ", ") + utf8(p.name);
        if (present(joinPath(root, p.old))) rename += (rename.empty() ? "" : ", ") + utf8(p.old) + " to " + utf8(p.name);
    }
    return wrong + " WinSxS_old, the source from before the last start over, is still there. It may be the good one, so do not delete it. "
           "To use it again, move these somewhere else: " + move + ". Then rename " + rename + ". Then open this folder again.";
}

void deleteOld(const RepairSource& source, Progress& progress, const std::function<void()>& begins) {
    auto& root = source.root();
    requireNoCleanUp(root);
    if (present(swappingFile(root))) throw Error("The new source is not completely in place yet. Open this folder again first.");
    if (auto advice = oldMayBeGood(source); !advice.empty()) throw Error(advice);
    if (!source.family()) throw Error("There is no repair source in " + utf8(source.winsxs()) + ", so the old one is not deleted.");
    progress.check();                                     // the last chance to cancel
    if (begins) begins();
    for (auto& p : kParts) {
        auto old = joinPath(root, p.old);
        if (p.name == std::wstring(L"WinSxS")) removeTree(old, progress, L"old-deleting");
        else removeTree(old);
    }
}

bool recover(const std::wstring& root, Progress& progress) {
    bool undone = false;
    if (present(joinPath(root, L"_removed"))) {
        if (storeMissing(root)) storeLost(root);
        History history(root);
        undone = finishKeep(root, history, progress);
    }
    undoIfLost(root);
    if (canSwap(root)) {
        if (progress.log) progress.log(L"Putting the new source of an earlier start over in place");
        auto failed = readFile(present(swappingFile(root)) ? swappingFile(root) : completeFile(root));
        if (!failed.empty() && progress.warn) progress.warn(L"These patches are not in that new source: " + wide({reinterpret_cast<const char*>(failed.data()), failed.size()}));
        if (auto inUse = swap(root, progress); !inUse.empty()) throw Error(inUse);
    }
    else if (requireOldIsSpare(root); present(newDir(root))) {
        if (!present(joinPath(root, L"WinSxS"))) storeLost(root);
        if (progress.log) progress.log(L"Deleting the unfinished new source of an earlier start over");
        removeTree(newDir(root), progress, L"new-deleting");
    }
    return undone;
}

}
