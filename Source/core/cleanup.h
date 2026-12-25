#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "components.h"
#include "source.h"

namespace forge {

struct SourceIndex {                                      // built once, on a worker thread
    // fullName: with the public key; "" if it cannot be read. reverse: it has an r folder, so its files can be turned back into the original ones
    struct Item { std::wstring folder, fullName, arch, language; Version version; uint64_t bytes; bool reverse = false; };
    std::vector<Item> items; uint64_t otherBytes = 0;     // Catalogs and the like
};
SourceIndex indexSource(const RepairSource&, Progress&);  // throws Error while an earlier clean-up or start over has not finished
std::set<uint32_t> parseBuilds(const std::wstring&);      // "10248,9974"; empty if it is anything else
uint32_t levelOf(const Row&);                             // "26200.10248" -> 10248; 0 for .NET ("10.0.9366.1") and the checkpoint: those rows always stay
std::vector<uint32_t> loadedLevels(const History&);       // last build number, newest first; not .NET rows, not the checkpoint

struct CleanPlan { std::vector<std::wstring> remove; uint64_t keepBytes = 0, removeBytes = 0;
    std::map<uint32_t, size_t> missing;                   // ticked build -> how many components on its lists are not in the source
    std::set<std::string> rows; };                        // the rows of builds.csv it was made for; with any other row it is out of date
CleanPlan planKeep(const SourceIndex&, const History&, uint32_t family, const std::set<uint32_t>& ticked);
// The last guard of planKeep, which decides by itself. Throws Error if a ticked build would lose a component on its list, or the newest
// version of a component up to that build, unless an exact list of that build, all of it in the source, leaves it out.
void checkPlan(const SourceIndex&, const History&, uint32_t family, const std::set<uint32_t>& ticked, const std::vector<std::wstring>& remove);
void applyKeep(RepairSource&, const CleanPlan&, const std::set<uint32_t>& ticked, Progress&);   // can be cancelled until the first move
// Ends an earlier clean-up, wherever it stopped; does nothing if there is none. Needs the lock of the folder.
//   _removed\plan.txt: carries it out. If builds.csv has a row it was not made for, undoes it instead: everything goes back into WinSxS, with a warning.
//     A damaged one is an Error, and nothing is moved or deleted.
//   _removed\done.txt: only rubbish is left, which it deletes.
//   neither: nobody knows what was meant to go, so it puts everything back into WinSxS.
// ticked: the builds of the clean-up to come. Throws Error, before anything moves, if the earlier one removes one of them.
// Returns true if it put back what had been moved away: what that clean-up should remove is there again.
bool finishKeep(const std::wstring& root, History&, Progress&, const std::set<uint32_t>& ticked = {});
// Where a clean-up stands on the disk, also after an error. Begun: folders may be in _removed already. Done: only the rest of _removed is left to delete
enum class CleanUp { None, Begun, Done };
CleanUp cleanUpOf(const std::wstring& root);

}
