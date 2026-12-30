// Loading one MSU or CAB: a port of the script's Add-Package
#include "components.h"
#include "loader.h"
#include "package.h"
#include "signature.h"
#include "wim.h"
#include "wimlist.h"
#include "workfolder.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace forge {

namespace {

using NameSet = std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual>;
template<class T> using NameMap = std::unordered_map<std::wstring, T, NoCaseHash, NoCaseEqual>;

bool same(const std::wstring& a, const wchar_t* b) { return NoCaseEqual()(a, b); }

// What the repair source holds
struct Held {
    FileMap files;
    NameSet folders;                                      // of components
    NameMap<std::vector<std::pair<Version, std::wstring>>> known;       // component name and language -> its folders, oldest first
    NameSet settings;                                     // component names and languages with a settings manifest
    bool has(const std::wstring& component) const { return folders.contains(component) || files.contains(L"Manifests\\" + component + L".manifest"); }
};

Held readHeld(const RepairSource& source, const Progress& progress) {
    Held held;
    held.files = source.inventory();
    for (auto& [path, size] : held.files) {
        progress.check();
        size_t cut = path.find(L'\\');
        if (cut == path.npos) continue;
        auto top = path.substr(0, cut), name = path.substr(cut + 1);
        bool settings = same(top, L"SettingsManifests");
        if (settings || same(top, L"Manifests")) {
            if (name.size() < 9 || !same(name.substr(name.size() - 9), L".manifest")) continue;
            auto key = knownKey(name.substr(0, name.size() - 9));
            if (key.empty()) continue;
            if (settings) held.settings.insert(key);
            else held.known[key];
        }
        else if (!held.folders.contains(top))
            if (auto c = parseComponent(top)) {
                held.folders.insert(top);
                held.known[knownKey(top)].emplace_back(c->version, top);
            }
    }
    for (auto& [key, folders] : held.known) std::ranges::sort(folders);
    return held;
}

// What to load: the components the repair source has in some version, plus new English or neutral ones that need no older file
struct Choice {
    NameMap<const Package*> picked;                       // component -> the package it comes from
    NameMap<std::vector<Piece>> todo;                     // those that are new here or have a missing or compressed file -> these files
    NameSet absent, foreign;                              // not picked: new ones that need an older file, so they are of features that the image does not have; and new ones in other languages
};

Choice choose(const std::vector<Package>& packages, const Held& held, const RepairSource& source, uint32_t family, const Progress& progress) {
    Choice choice;
    NameSet fresh, needOlder;
    for (auto& p : packages) {
        std::map<uint32_t, size_t> families;
        for (auto& m : p.manifests) {
            progress.check();
            auto c = parseComponent(m);
            if (!c) continue;
            auto& v = c->version.v;
            if (v[0] == 10 && v[1] == 0 && v[2] >= 10000 && v[2] <= 99999) families[v[2]]++;
            bool known = held.known.contains(knownKey(m));
            if (!known && !same(c->language, L"none") && !same(c->language, L"en-us")) { choice.foreign.insert(m); continue; }
            choice.picked[m] = &p;
            if (!known) fresh.insert(m);
        }
        auto most = std::ranges::max_element(families, {}, [](auto& f) { return f.second; });
        if (most != families.end() && most->first != family && !p.namesFamily) otherFamily(std::to_wstring(most->first), family);
    }
    for (auto& p : packages) {
        auto pieces = piecesOf(p, progress);
        size_t done = 0;
        for (auto& x : pieces) {
            progress.check();                             // a monthly patch opens tens of thousands of files here, for minutes
            if (progress.step) progress.step(L"Comparing files", ++done, pieces.size());
            auto it = choice.picked.find(x.component);
            if (it == choice.picked.end() || it->second != &p) continue;
            if (x.job.kind == Kind::NeedsBase && fresh.contains(x.component)) needOlder.insert(x.component);
            auto path = joinPath(x.component, x.path);
            bool here = held.files.contains(path);
            if (here) faultPoint(L"comparing");
            if (!here || isCompressed(joinPath(source.winsxs(), path))) choice.todo[x.component].push_back(std::move(x));
        }
    }
    for (auto& c : needOlder) { choice.picked.erase(c); choice.todo.erase(c); }
    choice.absent = std::move(needOlder);
    for (auto& [c, package] : choice.picked) if (!held.files.contains(L"Manifests\\" + c + L".manifest")) choice.todo[c];
    return choice;
}

// The manifests to load, and the catalogs that sign them, as files on disk
struct Signed { NameMap<std::wstring> manifests; std::vector<std::wstring> catalogs; };

Signed unpackManifests(const std::vector<Package>& packages, const Choice& choice, Progress& progress) {
    Signed result;
    for (auto& p : packages) {
        auto from = p.wim.empty() ? p.dir : joinPath(p.dir, L"m");
        std::vector<std::wstring> paths;
        for (auto& m : p.manifests)
            if (auto it = choice.picked.find(m); it != choice.picked.end() && it->second == &p && choice.todo.contains(m)) {
                paths.push_back(L"\\" + m + L".manifest");
                result.manifests[m] = from + paths.back();
            }
        for (auto& c : p.catalogs) {
            paths.push_back(L"\\" + c);
            result.catalogs.push_back(from + paths.back());
        }
        if (!p.wim.empty() && !paths.empty()) Wim(p.wim, progress).extract(1, paths, from);
    }
    return result;
}

// One job per missing file. The manifest says which files a component must have, and their hashes
std::vector<Job> rebuildJobs(Choice& choice, const NameMap<std::wstring>& manifests, const Held& held, const RepairSource& source, Progress& progress) {
    std::vector<std::pair<std::wstring, std::wstring>> order(manifests.begin(), manifests.end());
    std::vector<std::optional<Manifest>> lists(order.size());
    auto base = manifestBase(wcpDll(source.winsxs(), {held.folders.begin(), held.folders.end()}));
    forEachParallel(order.size(), L"Reading manifests", progress, [&](size_t i) { lists[i] = readManifest(order[i].second, base); });

    std::vector<Job> jobs;
    size_t unnamed = 0;
    for (size_t i = 0; i < order.size(); i++) {
        progress.check();
        auto& c = order[i].first;
        if (!lists[i]) throw Error("The manifest of " + utf8(c) + " cannot be read, nothing was copied.");
        auto it = held.known.find(knownKey(c));
        // Oldest first: updates build on the original release or on KB5043080. Newer files have a delta in r that turns them back into the original,
        // also those of this very component, if an image has them here packed
        auto bases = [&](const std::wstring& file) {
            std::vector<Base> found;
            if (it != held.known.end())
                for (auto& [version, folder] : it->second) {
                    if (!held.files.contains(joinPath(folder, file))) continue;
                    auto path = joinPath(source.winsxs(), folder), reverse = joinPath(L"r", file);
                    found.push_back({joinPath(path, file), held.files.contains(joinPath(folder, reverse)) ? joinPath(path, reverse) : L""});
                }
            return found;
        };
        auto target = [&](const std::wstring& file) { return joinPath(joinPath(source.staged(), c), file); };
        NameSet inUpdate;
        for (auto& x : choice.todo[c]) {
            if (!inUpdate.insert(x.path).second) throw Error("This update lists a file twice: " + utf8(joinPath(c, x.path)));
            Job j = std::move(x.job);
            j.target = target(x.path);
            auto hashOf = [&](const std::wstring& file) { auto f = lists[i]->files.find(file); return f == lists[i]->files.end() ? std::string() : f->second; };
            j.finalHash = hashOf(x.path);
            if (j.finalHash.empty()) {
                // Without it a wrong file would be taken as it is. Only the way back to the original of a file that has one may lack it, as in updates of Windows 10 from 2021:
                // what anyBase in delta.cpp makes with it is taken only if it leads to the SHA-256 of another file
                if (j.kind != Kind::Whole || !same(x.path.substr(0, 2), L"r\\") || hashOf(x.path.substr(2)).empty()) throw Error("The manifest of " + utf8(c) + " has no SHA-256 for " + utf8(x.path) + ". Nothing was copied.");
                unnamed++;
            }
            if (j.kind == Kind::NeedsBase) j.bases = bases(x.path);
            jobs.push_back(std::move(j));
        }
        // Microsoft leaves out files that did not change
        for (auto& [file, hash] : lists[i]->files) {
            checkedPath(file);
            if (inUpdate.contains(file) || held.files.contains(joinPath(c, file))) continue;
            Job j;
            j.kind = Kind::Unchanged;
            j.finalHash = hash;
            j.target = target(file);
            j.bases = bases(file);
            jobs.push_back(std::move(j));
        }
    }
    if (unnamed && progress.log) progress.log(std::to_wstring(unnamed) + L" files that lead back to older versions have no SHA-256 in this update. What is made with them is checked");
    return jobs;
}

void runAll(std::vector<Job>& jobs, const char* problem, const RepairSource& source, Progress& progress) {
    runJobs(jobs, progress);
    size_t bad = 0;
    const Job* first = nullptr;
    unsigned long error = ERROR_SUCCESS;
    for (auto& j : jobs) {
        if (j.error.empty()) continue;
        if (!bad++) first = &j;
        if (j.error.find("(Windows error " + std::to_string(ERROR_DISK_FULL) + ")") != j.error.npos) error = ERROR_DISK_FULL;
    }
    if (!bad) return;
    auto full = diskFullText(source.root(), error);
    throw Error(std::to_string(bad) + problem + utf8(first->target.substr(source.staged().size() + 1)) + " " + first->error + (full.empty() ? "" : ". " + full));
}

// What one load did
struct Outcome { MoveResult moved; size_t skipped = 0; NameSet left; std::vector<std::wstring> components; };

// "900 parts belong to features that this image does not have, and 85,125 to other languages. They are not in the source." "" if there are none
std::wstring notTaken(size_t features, size_t languages) {
    if (!features && !languages) return L"";
    auto count = [](size_t n) {
        auto s = std::to_wstring(n);
        for (auto at = (int)s.size() - 3; at > 0; at -= 3) s.insert(at, 1, L',');
        return s;
    };
    const size_t first = features ? features : languages;
    return count(first) + (first == 1 ? L" part belongs" : L" parts belong") + (features ? L" to features that this image does not have" : L" to other languages") +
        (features && languages ? L", and " + count(languages) + L" to other languages" : L"") + (features + languages == 1 ? L". It is" : L". They are") + L" not in the source.";
}

Outcome bringIn(const std::vector<Package>& packages, RepairSource& source, uint32_t family, Progress& progress) {
    auto held = readHeld(source, progress);
    auto choice = choose(packages, held, source, family, progress);
    if (const auto text = notTaken(choice.absent.size(), choice.foreign.size()); !text.empty() && progress.log) progress.log(text);
    if (progress.debug) for (auto& c : choice.absent) progress.debug(L"Not in this image: " + c);
    auto origin = unpackManifests(packages, choice, progress);
    auto jobs = rebuildJobs(choice, origin.manifests, held, source, progress);
    if (progress.log) progress.log(std::to_wstring(choice.picked.size()) + L" components needed, " + std::to_wstring(origin.manifests.size()) + L" not complete here yet, " + std::to_wstring(jobs.size()) + L" files to rebuild");
    faultPoint(L"write");
    runAll(jobs, " files are not usable, nothing was copied. First: ", source, progress);

    // A component is added complete or not at all
    Outcome outcome;
    auto relative = [&](const Job& j) { return j.target.substr(source.staged().size() + 1); };
    auto componentOf = [&](const Job& j) { auto path = relative(j); return path.substr(0, path.find(L'\\')); };
    for (auto& j : jobs) if (j.baseMissing) { outcome.skipped++; outcome.left.insert(componentOf(j)); }
    FileMap files;
    for (auto& j : jobs) if (!outcome.left.contains(componentOf(j))) files[relative(j)] = j.size;

    // Manifests and catalogs go in as they are
    std::vector<Job> copies;
    auto copy = [&](const std::wstring& to, const std::wstring& from) {
        if (held.files.contains(to) || !files.emplace(to, 0).second) return;
        copies.push_back(wholeFile(from));
        copies.back().target = joinPath(source.staged(), to);
    };
    for (auto& [c, from] : origin.manifests) {
        if (outcome.left.contains(c)) continue;
        copy(L"Manifests\\" + c + L".manifest", from);
        // Settings manifests are plain copies of the normal one; only some components have them
        if (held.settings.contains(knownKey(c))) copy(L"SettingsManifests\\" + c + L".manifest", from);
    }
    for (auto& from : origin.catalogs) {                  // named after their own hash
        progress.check();
        auto name = wide(sha256File(from));
        std::ranges::transform(name, name.begin(), towlower);
        copy(L"Catalogs\\" + name + L".cat", from);
    }
    runAll(copies, " manifests or catalogs could not be read, nothing was copied. First: ", source, progress);
    for (auto& j : copies) files[relative(j)] = j.size;

    // The later clean-up trusts this list: all that is here afterwards, so also one that was here before and could not be completed now
    for (auto& [c, package] : choice.picked) if (!outcome.left.contains(c) || held.has(c)) outcome.components.push_back(c);
    faultPoint(L"extracted");
    progress.check();                                     // the last chance to cancel
    outcome.moved = source.moveStaged(files, held.files);
    return outcome;
}

std::string olderFileHint(RepairSource& source, uint32_t family) {
    auto rows = source.history().rows();
    const bool loaded = std::ranges::any_of(rows, [](auto& r) { return same(r.edition, kCheckpointKb); }), complete = loaded || !checkpointOfFamily(family);
    // The first release, such as 26100.1
    const bool original = std::ranges::any_of(rows, [](auto& r) { return r.id.find(L'/') != r.id.npos && _wtoi(r.build.c_str() + r.build.rfind(L'.') + 1) <= 1; });
    if (complete && original) return ". An older file these build on is missing. This image is the original one, so no other image has it either.";
    if (complete && !loaded) return ". An older file these build on is missing. Load an ISO or WIM that still has it, then add this patch again.";
    return std::string(" because an older file they build on is missing. ") +
        (loaded ? "KB5043080 is loaded, so the original 26100.1 file is what is missing. Load a WIM or ISO that still has it (not cleaned with ResetBase), then run this again."
                : "Put the KB5043080 MSU in the same folder and run this again.");
}

}

// shortcut: rough estimate, replace if it ever refuses a load that would fit
Needs needsOf(const std::wstring& update) {
    const uint64_t size = fs::file_size(longPath(update));
    return {firstBytes(update) == "MSCF" ? size * 3 : size / 5 * 6, size * 2};
}

void requireRoom(const std::wstring& work, const std::wstring& source, const Needs& needs) {
    if (NoCaseEqual()(volumeOf(work), volumeOf(source))) return requireSpace(source, needs.work + needs.source);
    requireSpace(work, needs.work);
    requireSpace(source, needs.source);
}

// Adds what the repair source needs from one MSU or CAB
void addPackage(const std::wstring& file, RepairSource& source, Progress& progress) {
    auto log = [&](const std::wstring& text) { if (progress.log) progress.log(text); };
    source.requireReady();
    log(file);
    const HeldFile held(file);                            // so what is checked here is what is unpacked below
    const auto real = held.realPath();                    // file is only for people from here on: a link in it can be turned
    auto id = wide(sha256File(real, &progress));
    if (source.history().isLoaded(id)) return log(L"Already loaded, skipped");
    std::error_code ec;
    uint32_t family = source.family();
    if (!family || !fs::exists(longPath(joinPath(source.winsxs(), L"Manifests")), ec))
        throw Error("The repair source is empty. Load a WIM or ISO of this Windows version first, so there is something to update.");
    if (progress.step) progress.step(L"Checking the signature", 0, 1);
    held.requireMicrosoft();
    progress.check();

    std::wstring build, kb;
    Outcome outcome;
    try {
        source.newStaging();                              // first: what a killed load left there can be many GB
        WorkFolder work;
        faultPoint(L"space");
        requireRoom(work.path, source.root(), needsOf(real));
        log(L"Unpacking...");
        auto packages = openPackages(real, joinPath(work.path, L"p"), family, progress);
        auto main = mainOf(packages);
        build = main->build;
        kb = main->kb;
        std::erase_if(packages, [](auto& p) { return !p.needed; });
        if (!packages.empty()) {
            log(kb + L" " + build);
            outcome = bringIn(packages, source, family, progress);
        }
        else {
            log(L"Holds nothing for a repair source (recovery or setup files), not needed");
            source.dropStaging();
        }
    }
    catch (...) {
        source.dropStaging();
        throw;
    }
    faultPoint(L"moved");
    recordLoad(build, kb, outcome.moved, outcome.skipped, file, id, outcome.components, source, progress);
    if (!outcome.left.empty()) {
        const auto breakdown = groupLeftOut({outcome.left.begin(), outcome.left.end()});
        if (progress.log) progress.log(L"Left out breakdown: " + breakdown);
        if (progress.warn) progress.warn(std::to_wstring(outcome.left.size()) + L" components were left out" + wide(olderFileHint(source, family)) + L" First: " + *outcome.left.begin());
    }
    if (progress.debug) for (auto& c : outcome.left) progress.debug(L"Left out: " + c);
}

}
