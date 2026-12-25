// Clean up by keeping chosen builds. The rules are in the design, "Clean up: keep only the builds I tick"
#include "cleanup.h"
#include "delta.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace forge {

namespace {

using NameSet = std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual>;
template<class T> using NameMap = std::unordered_map<std::wstring, T, NoCaseHash, NoCaseEqual>;

const std::wstring kManifest = L".manifest";

bool same(std::wstring_view a, std::wstring_view b) { return NoCaseEqual()(std::wstring(a), std::wstring(b)); }
bool shortened(const std::wstring& name) { return name.find(L"..") != name.npos; }
std::wstring removedDir(const std::wstring& root) { return joinPath(root, L"_removed"); }
std::wstring planFile(const std::wstring& root) { return joinPath(removedDir(root), L"plan.txt"); }
std::wstring doneFile(const std::wstring& root) { return joinPath(removedDir(root), L"done.txt"); }
const wchar_t* const kManifestDirs[] = {L"Manifests", L"SettingsManifests"};

std::wstring joined(const std::set<uint32_t>& builds) {
    std::wstring text;
    for (auto b : builds) text += (text.empty() ? L"" : L",") + std::to_wstring(b);
    return text;
}

void requireLoaded(const History& history, const std::set<uint32_t>& ticked) {
    if (ticked.empty()) throw Error("Choose at least one build to keep.");
    auto levels = loadedLevels(history);
    for (auto t : ticked)
        if (!std::ranges::count(levels, t)) throw Error("Build " + std::to_string(t) + " is not in builds.csv, so it cannot be kept.");
}

template<class F> void forEachEntry(const std::wstring& dir, const Progress& progress, F f) {
    std::error_code ec;
    for (fs::directory_iterator it(longPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        progress.check();
        f(*it);
    }
    if (ec) throw Error(errorText("Cannot read", dir, ec.value()));
}

// What a clean-up moved away: component folders and manifests, as paths that are the same below WinSxS
std::vector<std::wstring> partsIn(const std::wstring& removed) {
    std::vector<std::wstring> parts;
    if (isLink(removed)) return parts;                    // not made by a clean-up
    for (auto& name : namesIn(removed)) if (parseComponent(name)) parts.push_back(name);
    for (auto dir : kManifestDirs) for (auto& name : namesIn(joinPath(removed, dir))) parts.push_back(joinPath(dir, name));
    return parts;
}

struct Plan { std::set<uint32_t> ticked; std::set<std::string> rows; std::vector<std::wstring> folders; };   // rows: those of builds.csv when it was made

std::string rowKey(const Row& r) {
    auto text = utf8(r.build + L"\n" + r.id + L"\n" + r.loaded + L"\n" + std::to_wstring(r.added) + L"\n" + std::to_wstring(r.skipped));
    return sha256({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

// The rows of builds.csv that a plan was not made for, as text; also one that was loaded again since: its list may be another
std::wstring loadedSince(const std::set<std::string>& rows, const History& history) {
    std::wstring text;
    for (auto& r : history.rows()) if (!rows.contains(rowKey(r))) text += (text.empty() ? L"" : L", ") + r.build + L" " + r.edition;
    return text;
}

// The file can be years old or edited: whatever is not exactly what applyKeep writes stops everything
Plan readPlan(const std::wstring& file, const History& history) {
    auto bytes = readFile(file);
    auto checked = checkedLines({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    std::wstring text = wide(checked.value_or(""));
    Plan plan;
    bool good = !text.empty();
    for (size_t at = 0, end; good && at < text.size(); at = end + 1) {
        end = text.find(L'\n', at);
        auto line = text.substr(at, end - at);
        if (!at) {
            plan.ticked = parseBuilds(line);
            auto levels = loadedLevels(history);
            good = !plan.ticked.empty() && std::ranges::all_of(plan.ticked, [&](uint32_t t) { return std::ranges::count(levels, t) > 0; });
        }
        else if (line.starts_with(L"row ")) plan.rows.insert(utf8(line.substr(4)));
        else {
            good = isSafeRelative(line) && line.find_first_of(L"\\/") == line.npos && parseComponent(line);
            plan.folders.push_back(line);
        }
    }
    if (!good) throw Error("The plan of an earlier clean-up is damaged: " + utf8(file) + ". Nothing was moved or deleted. Move only that file somewhere else, then open this folder again: "
                           "what had been moved away is then first put back into WinSxS.");
    return plan;
}

// One rename. Returns 0, "not found", or "already exists"
DWORD tryMove(const std::wstring& from, const std::wstring& to, DWORD flags = 0) {
    DWORD error = moveFile(from, to, flags);
    if (!error) return 0;
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return ERROR_FILE_NOT_FOUND;
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) return ERROR_ALREADY_EXISTS;
    throw Error(errorText("Cannot move", from, error) + (isInUse(error) ? ". A PC may be reading it." : ".") + " Open this folder again to finish it.");
}

// From _removed into WinSxS. What was loaded there again in the meantime may have fewer files, so it gets those it lacks;
// of files on both sides its own stays, unless only that one is compressed. What is left in _removed is of no more use
void putBack(const std::wstring& from, const std::wstring& to) {
    DWORD error = tryMove(from, to);
    if (error == ERROR_ALREADY_EXISTS) {
        bool folder = fs::is_directory(longPath(from));
        if (isLink(from) || isLink(to) || folder != fs::is_directory(longPath(to)))
            throw Error("Cannot make one of " + utf8(from) + " and " + utf8(to) + ": one is a link, or only one is a folder. Neither was deleted. Move the wrong one somewhere else, then open this folder again.");
        if (folder) {
            for (auto& name : namesIn(from)) putBack(joinPath(from, name), joinPath(to, name));
            return;
        }
        if (!isCompressed(to) || isCompressed(from)) return;
        SetFileAttributesW(longPath(to).c_str(), FILE_ATTRIBUTE_NORMAL);      // a read-only file cannot be replaced
        error = tryMove(from, to, MOVEFILE_REPLACE_EXISTING);
    }
    if (error == ERROR_FILE_NOT_FOUND) throw Error(errorText("Cannot put back", from, error) + ".");         // never go on to delete it
    if (!error) faultPoint(L"clean-back");
}

void putAllBack(const std::wstring& root) {
    for (auto& p : partsIn(removedDir(root))) putBack(joinPath(removedDir(root), p), joinPath(joinPath(root, L"WinSxS"), p));
}

// Not found: moved before an interruption, or the component has no such part
void moveAway(const std::wstring& from, const std::wstring& to) {
    DWORD error = tryMove(from, to);
    if (error == ERROR_ALREADY_EXISTS) {                  // a load that was itself interrupted brought it back: make one whole copy of the two
        putBack(to, from);
        removeTree(to);
        error = tryMove(from, to);
    }
    if (error == ERROR_ALREADY_EXISTS) throw Error(errorText("Cannot move", from, error) + ". Open this folder again to finish it.");
    if (!error) faultPoint(L"clean-moving");
}

// Each step can be repeated, and none can be cancelled: half a clean-up is of no use to anyone
void carryOut(const Plan& plan, const std::wstring& root, History& history, Progress& progress) {
    auto removed = removedDir(root), winsxs = joinPath(root, L"WinSxS");
    for (auto dir : kManifestDirs) makeDirs(joinPath(removed, dir));
    for (size_t i = 0; i < plan.folders.size(); i++) {
        auto& f = plan.folders[i];
        for (auto& part : {f, L"Manifests\\" + f + kManifest, L"SettingsManifests\\" + f + kManifest}) moveAway(joinPath(winsxs, part), joinPath(removed, part));
        if (progress.step) progress.step(L"Moving", i + 1, plan.folders.size());
    }
    faultPoint(L"clean-moved");
    history.keepOnly([&](const Row& r) { auto level = levelOf(r); return !level || plan.ticked.contains(level); });
    faultPoint(L"clean-history");
    // From here on _removed holds only rubbish, and the plan must not be carried out on what is loaded later
    if (!MoveFileExW(longPath(planFile(root)).c_str(), longPath(doneFile(root)).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw Error(errorText("Cannot rename", planFile(root), GetLastError()) + ". Open this folder again to finish it.");
    faultPoint(L"clean-done");
}

void clearRemoved(const std::wstring& root, Progress& progress) {
    auto removed = removedDir(root);
    if (!present(removed)) return;
    bool done = present(doneFile(root));
    try { removeTree(removed, progress, L"clean-deleting", L"done.txt"); }      // that one last: without it, the rest would be put back
    catch (const Error& e) {
        throw Error(std::string(e.what()) + (done ? ". The clean-up itself is done." : ". All that the clean-up had moved away is back in WinSxS.") +
                    " Open this folder again to delete the rest of " + utf8(removed) + ".");
    }
}

// 5.82 and 6.0 of one name are used side by side, so each counts by itself
std::wstring componentKey(const SourceIndex::Item& i) {
    return std::to_wstring(i.version.v[0]) + L"." + std::to_wstring(i.version.v[1]) + L"|" + i.arch + L"|" + i.language + L"|" + i.fullName;
}

}

std::set<uint32_t> parseBuilds(const std::wstring& text) {
    static const std::wregex all(LR"(\d{1,9}(,\d{1,9})*)"), one(LR"(\d+)");
    std::set<uint32_t> builds;
    if (text.size() <= 2000 && std::regex_match(text, all))     // longer text can exhaust the stack of std::regex
        for (std::wsregex_iterator it(text.begin(), text.end(), one), end; it != end; ++it) builds.insert(std::stoul(it->str()));
    return builds;
}

uint32_t levelOf(const Row& row) {
    static const std::wregex re(LR"((\d{5})\.(\d{1,9}))");
    std::wsmatch m;
    if (!std::regex_match(row.build, m, re)) return 0;
    uint32_t level = std::stoul(m[2]);
    return level == checkpointOfFamily(std::stoul(m[1])) ? 0 : level;
}

std::vector<uint32_t> loadedLevels(const History& history) {
    std::set<uint32_t, std::greater<>> levels;
    for (auto& r : history.rows()) if (auto level = levelOf(r)) levels.insert(level);
    return {levels.begin(), levels.end()};
}

SourceIndex indexSource(const RepairSource& source, Progress& progress) {
    source.requireReady();
    if (present(planFile(source.root())) || (!present(doneFile(source.root())) && !partsIn(removedDir(source.root())).empty()))
        throw Error("An earlier clean-up of " + utf8(source.root()) + " has not finished. Open this folder again to finish it.");
    SourceIndex index;
    NameMap<size_t> known;
    auto itemOf = [&](const std::wstring& name) -> SourceIndex::Item* {
        if (auto it = known.find(name); it != known.end()) return &index.items[it->second];
        auto c = parseComponent(name);
        if (!c) return nullptr;
        known[name] = index.items.size();
        return &index.items.emplace_back(name, c->name, c->arch, c->language, c->version, 0);
    };

    struct Folder { std::wstring name; uint64_t bytes = 0; bool readable = true, reverse = false; };
    std::vector<Folder> folders;
    forEachEntry(source.winsxs(), progress, [&](const fs::directory_entry& e) {
        auto name = e.path().filename().wstring();
        if (!e.is_directory()) index.otherBytes += e.file_size();
        else if (!same(name, L"Manifests") && !same(name, L"SettingsManifests")) { itemOf(name); folders.push_back({name}); }
    });
    for (bool settings : {false, true}) {
        auto dir = joinPath(source.winsxs(), settings ? L"SettingsManifests" : L"Manifests");
        if (!present(dir)) continue;
        forEachEntry(dir, progress, [&](const fs::directory_entry& e) {
            if (e.is_directory()) return;
            auto name = e.path().filename().wstring();
            bool manifest = name.size() > kManifest.size() && same(name.substr(name.size() - kManifest.size()), kManifest);
            if (manifest) name.resize(name.size() - kManifest.size());
            // A settings manifest is an extra copy: alone it is no component
            auto item = manifest && (!settings || known.contains(name)) ? itemOf(name) : nullptr;
            (item ? item->bytes : index.otherBytes) += e.file_size();
        });
    }

    forEachParallel(folders.size(), L"Measuring folders", progress, [&](size_t i) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(longPath(joinPath(source.winsxs(), folders[i].name)), ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec)) if (auto size = it->file_size(ec); !ec) folders[i].bytes += size;
            if (!it.depth() && same(it->path().filename().wstring(), L"r") && it->is_directory(ec)) folders[i].reverse = true;
        }
        folders[i].readable = !ec;
    });
    for (auto& f : folders) {
        auto item = itemOf(f.name);
        (item ? item->bytes : index.otherBytes) += f.bytes;
        if (item && !f.readable) item->fullName.clear();
        if (item) item->reverse = f.reverse;
    }

    // Windows shortens long names, so different components can look alike: the manifest has the full name
    std::vector<SourceIndex::Item*> unclear;
    std::vector<std::wstring> names;
    for (auto& i : index.items) {
        names.push_back(i.folder);
        if (!i.fullName.empty() && shortened(i.folder)) unclear.push_back(&i);
    }
    if (unclear.empty()) return index;
    auto base = manifestBase(wcpDll(source.winsxs(), names));
    forEachParallel(unclear.size(), L"Reading manifests", progress, [&](size_t n) {
        auto& i = *unclear[n];
        auto manifest = readManifest(joinPath(source.winsxs(), L"Manifests\\" + i.folder + kManifest), base);
        if (shortened(i.language)) i.language = !manifest ? L"" : same(manifest->language, L"neutral") ? L"none" : manifest->language;
        bool clear = manifest && !manifest->name.empty() && !i.language.empty();
        i.fullName = clear ? manifest->name + i.fullName.substr(i.fullName.rfind(L'_')) : L"";      // the public key is never shortened
    });
    return index;
}

CleanPlan planKeep(const SourceIndex& index, const History& history, uint32_t family, const std::set<uint32_t>& ticked) {
    requireLoaded(history, ticked);
    NameSet here, listed;                                 // listed: rule 1
    for (auto& i : index.items) here.insert(i.folder);
    std::vector<uint32_t> newestUpTo;                     // rule 2: the ticked builds without a list that says it all
    CleanPlan plan;
    auto rows = history.rows();
    for (auto& r : rows) plan.rows.insert(rowKey(r));
    for (auto t : ticked) {
        bool image = false, exact = true;
        NameSet missing;
        for (auto& r : rows) {
            if (levelOf(r) != t) continue;
            auto list = history.componentsOf(r);
            for (auto& name : list.names) (here.contains(name) ? listed : missing).insert(name);
            if (!list.exact) exact = false;
            else if (!same(r.edition.substr(0, 2), L"KB")) image = true;            // a patch lists only what it changed
        }
        if (!missing.empty()) plan.missing[t] = missing.size();
        if (!image || !exact || !missing.empty()) newestUpTo.push_back(t);
    }

    std::vector<bool> keep(index.items.size());
    NameMap<std::map<uint32_t, std::vector<size_t>>> components;        // the same component -> last version number -> its items
    for (size_t i = 0; i < index.items.size(); i++) {
        auto& item = index.items[i];
        auto& v = item.version.v;
        keep[i] = listed.contains(item.folder);
        if (item.fullName.empty() || v[2] != family) keep[i] = true;                // unreadable, or rule 4
        else components[componentKey(item)][v[3]].push_back(i);
    }
    for (auto& [name, versions] : components) {
        auto keepAll = [&](const std::vector<size_t>& items) { for (auto i : items) keep[i] = true; };
        keepAll(versions.begin()->second);                // rule 3: the oldest
        // And the oldest that can be turned back into the original: an update older than the image may have become the oldest
        auto back = std::ranges::find_if(versions, [&](auto& v) { return std::ranges::any_of(v.second, [&](size_t i) { return index.items[i].reverse; }); });
        if (back != versions.end()) keepAll(back->second);
        auto keepNewest = [&](uint32_t limit) {
            auto it = versions.upper_bound(limit);
            for (int n = 0; n < 2 && it != versions.begin(); n++) keepAll((--it)->second);
        };
        keepNewest(checkpointOfFamily(family));           // rule 3: what patches build on
        for (auto limit : newestUpTo) keepNewest(limit);  // rule 2
    }
    plan.keepBytes = index.otherBytes;
    for (size_t i = 0; i < keep.size(); i++) {
        (keep[i] ? plan.keepBytes : plan.removeBytes) += index.items[i].bytes;
        if (!keep[i]) plan.remove.push_back(index.items[i].folder);
    }
    if (plan.remove.size() == index.items.size()) throw Error("Nothing would be left of this repair source, so it is not cleaned up.");
    checkPlan(index, history, family, ticked, plan.remove);
    return plan;
}

void checkPlan(const SourceIndex& index, const History& history, uint32_t family, const std::set<uint32_t>& ticked, const std::vector<std::wstring>& remove) {
    NameSet here, gone(remove.begin(), remove.end());
    for (auto& i : index.items) here.insert(i.folder);
    for (auto build : ticked) {
        auto loses = [&](const std::wstring& name) {
            throw Error("Build " + std::to_string(build) + " would lose " + utf8(name) + ", so nothing is cleaned up. This is a fault in the program.");
        };
        size_t images = 0, doubtful = 0;
        for (auto& r : history.rows()) {
            if (levelOf(r) != build) continue;
            auto list = history.componentsOf(r);
            images += !same(r.edition.substr(0, 2), L"KB");
            doubtful += !list.exact;
            for (auto& name : list.names) {
                if (gone.contains(name)) loses(name);
                doubtful += !here.contains(name);
            }
        }
        if (images && !doubtful) continue;                // the lists say it all
        std::unordered_map<std::wstring, uint32_t, NoCaseHash, NoCaseEqual> newest;
        auto candidate = [&](const SourceIndex::Item& i) { return i.version.v[2] == family && i.version.v[3] <= build; };
        for (auto& i : index.items) if (candidate(i)) { auto& n = newest[componentKey(i)]; n = std::max(n, i.version.v[3]); }
        for (auto& i : index.items) if (candidate(i) && gone.contains(i.folder) && i.version.v[3] == newest[componentKey(i)]) loses(i.folder);
    }
}

void applyKeep(RepairSource& source, const CleanPlan& plan, const std::set<uint32_t>& ticked, Progress& progress) {
    auto& root = source.root();
    auto& history = source.history();
    source.requireReady();
    if (auto since = loadedSince(plan.rows, history); !since.empty())
        throw Error(utf8(L"Loaded after this clean-up was planned: " + since + L". Nothing was moved or deleted. Plan the clean-up again."));
    finishKeep(root, history, progress, ticked);
    requireLoaded(history, ticked);
    progress.check();                                     // the last chance to cancel

    std::string text = utf8(joined(ticked)) + "\n";
    for (auto& r : plan.rows) text += "row " + r + "\n";
    for (auto& f : plan.remove) text += utf8(f) + "\n";
    auto file = planFile(root), temp = file + L".tmp";
    makeDirs(removedDir(root));
    writeFlushed(temp, withChecksum(text));
    auto checked = readPlan(temp, history);               // never put a plan in place that could not be finished
    if (!MoveFileExW(longPath(temp).c_str(), longPath(file).c_str(), MOVEFILE_WRITE_THROUGH)) throw Error(errorText("Cannot create", file, GetLastError()));
    faultPoint(L"clean-planned");
    if (progress.log) progress.log(L"Removing " + std::to_wstring(checked.folders.size()) + L" components");
    carryOut(checked, root, history, progress);
    clearRemoved(root, progress);
}

CleanUp cleanUpOf(const std::wstring& root) { return present(planFile(root)) ? CleanUp::Begun : present(doneFile(root)) ? CleanUp::Done : CleanUp::None; }

bool finishKeep(const std::wstring& root, History& history, Progress& progress, const std::set<uint32_t>& ticked) {
    bool undone = false;
    if (present(planFile(root))) {
        auto plan = readPlan(planFile(root), history);
        auto kept = joined(plan.ticked);
        std::set<uint32_t> lost;
        std::ranges::set_difference(ticked, plan.ticked, std::inserter(lost, lost.end()));
        if (auto since = loadedSince(plan.rows, history); !since.empty()) {
            if (progress.warn) progress.warn(L"The earlier clean-up that keeps " + kept + L" is undone, because these were loaded since: " + since + L". What it had moved away is put back into WinSxS. You can plan it again.");
            // The plan goes first: after a stop from here on, it must not be carried out on what is put back
            if (tryMove(planFile(root), joinPath(removedDir(root), L"undone.txt"), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw Error(errorText("Cannot rename", planFile(root), ERROR_FILE_NOT_FOUND) + ".");
            faultPoint(L"clean-retired");
            putAllBack(root);
            undone = true;
        }
        else if (!lost.empty())
            throw Error(utf8(L"An earlier clean-up that keeps " + kept + L" has not finished, and it removes " + joined(lost) + L". Nothing was moved now. Either finish it by choosing only builds it keeps, then load " +
                             joined(lost) + L" again. Or move only " + planFile(root) + L" somewhere else: the next clean-up then first puts back what had been moved away."));
        else {
            if (progress.log) progress.log(L"Finishing an earlier clean-up. It keeps " + kept + L" and removes " + std::to_wstring(plan.folders.size()) + L" components.");
            carryOut(plan, root, history, progress);
        }
    }
    else if (!present(doneFile(root)) && !partsIn(removedDir(root)).empty()) {
        if (progress.warn) progress.warn(L"An earlier clean-up stopped and has no plan any more. What it had moved away is put back into WinSxS.");
        putAllBack(root);
        undone = true;
    }
    clearRemoved(root, progress);
    return undone;
}

}
