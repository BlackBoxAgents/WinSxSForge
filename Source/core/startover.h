#pragma once
#include <string>
#include <vector>
#include "source.h"
#include "util.h"

namespace forge {

struct StartOver { std::wstring image; std::vector<std::wstring> patches; };
enum class SwapResult { Done, InUse, Halfway };

// Builds a complete new source in _new, beside the one in use. Returns "" or the text about patches that failed.
// If the image fails or the user cancels, it throws and _new is gone.
std::wstring buildFresh(RepairSource&, const StartOver&, Progress&);
// Puts the source of _new in place, and keeps the old one as WinSxS_old, builds_old.csv and builds_old.
// InUse: a PC reads the old one, so it is still in place. Halfway: the old one could not go back in place either. This can be called again after both.
SwapResult swapIn(RepairSource&, Progress&);
// Where a start over stands on the disk, also after an error. Ready: the old source is in use, the new one waits in _new.
// Halfway: some parts of the new one may be in place. Placed: all are, and only the rest of _new is left
enum class Swap { None, Ready, Halfway, Placed };
Swap swapOf(const std::wstring& root);
// The three old names, if there. Throws Error if WinSxS does not hold a repair source. begins: called when nothing can stop it any more, just before the first file goes
void deleteOld(const RepairSource&, Progress&, const std::function<void()>& begins = {});
// What to do if WinSxS is damaged and there is a WinSxS_old, which may then be the only good source; "" if it is not so
std::string oldMayBeGood(const RepairSource&);
// Ends what an earlier run left unfinished: first a clean-up (finishKeep), then starting over. Needs the lock of the folder.
// Throws Error if it cannot; then no source is harmed and the next call tries again. Returns true if it undid a clean-up.
//   _new\swapping: the swap has begun, and is completed. If a file is in use, the old source goes back in place until the next call.
//   _new\complete, with a WinSxS and a builds.csv: the swap is begun. complete becomes swapping, and holds the text about patches that failed.
//   An empty WinSxS counts as none, because the script makes one before it waits for the lock.
//   neither: _new is of no use, and deleted.
bool recover(const std::wstring& root, Progress&);

}
