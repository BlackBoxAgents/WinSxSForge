#include "jobs.h"
#include "download.h"
#include "startover.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <optional>

namespace forge {

namespace {

bool isThere(const std::wstring& folder, const wchar_t* name) { return present(joinPath(folder, name)); }

// One that was interrupted counts too
bool hasSource(const std::wstring& folder) {
    return std::ranges::any_of(std::initializer_list<const wchar_t*>{L"WinSxS", L"builds.csv", L"_new", L"_removed", L"WinSxS_old"}, [&](auto name) { return isThere(folder, name); });
}

std::wstring joined(const std::vector<uint32_t>& builds) {
    std::wstring text;
    for (auto b : builds) text += (text.empty() ? L"" : L", ") + std::to_wstring(b);
    return text;
}

void addLine(std::wstring& text, const std::wstring& line) { if (!line.empty()) text += (text.empty() ? L"" : L"\n") + line; }

bool sameRow(const Row& a, const Row& b) { return a.id == b.id && a.build == b.build && a.loaded == b.loaded && a.added == b.added && a.skipped == b.skipped; }

// What builds.csv has now and did not have before, in words. none: the list cannot be read
std::optional<std::wstring> addedSince(const std::vector<Row>& before, const std::wstring& folder, const Progress& progress) {
    std::wstring text;
    try {
        for (auto& r : History(folder).rows()) {
            if (std::ranges::any_of(before, [&](auto& b) { return sameRow(b, r); })) continue;
            auto bytes = progress.addedBytes.find(r.id + L" " + r.build);      // none: not loaded by this program just now
            auto line = r.edition + L" (" + r.build + L"): " + std::to_wstring(r.added) + L" files added, " + (bytes != progress.addedBytes.end() ? sizeText(bytes->second) : r.gb + L" GB");
            if (r.replaced) line += L", " + std::to_wstring(r.replaced) + L" compressed files replaced by whole ones";
            if (r.skipped) line += L", " + std::to_wstring(r.skipped) + L" files left out because older ones they build on are missing";
            addLine(text, line);
        }
    }
    catch (const std::exception&) { return std::nullopt; }
    return text;
}

// What a stop or an error can have left half done in this source, from what is on the disk
std::wstring halfDone(const RepairSource& source) {
    std::wstring text;
    if (source.unlisted) addLine(text, L"Files may have been added that builds.csv does not list. They do no harm. Load the same patch or image again to complete it.");
    if (cleanUpOf(source.root()) == CleanUp::Begun) addLine(text, L"The clean-up has begun, but is not finished. It goes on as soon as this folder is opened again.");
    auto swap = swapOf(source.root());
    if (swap == Swap::Ready) addLine(text, L"The old source is still in use. The new one is ready, and is put in place when this folder is opened again.");
    if (swap == Swap::Halfway) addLine(text, L"The new source is not completely in place. It goes on as soon as this folder is opened again. Until then, rename and delete nothing else in this folder.");
    return text;
}

// The text goes into a question instead of the list of warnings: after Retry it is no longer true
SwapResult swapQuietly(RepairSource& source, Progress& progress, std::wstring& inUse) {
    struct Restore { Progress& p; std::function<void(const std::wstring&)> warn = p.warn; ~Restore() { p.warn = std::move(warn); } } restore{progress};
    progress.warn = [&](const std::wstring& text) {
        inUse = text;
        if (progress.log) progress.log(text);
    };
    return swapIn(source, progress);
}

bool begunCleanUp(const std::wstring& folder) { return cleanUpOf(folder) == CleanUp::Begun; }

// Whether opening the folder carried out the clean-up that had begun. With undone.txt it is still being put back, because a file is in use
bool carriedOut(const RepairSource& source, bool begun) { return begun && !source.undone && !begunCleanUp(source.root()) && !isThere(source.root(), L"_removed\\undone.txt"); }

// Makes WinSxS.wim. Returns true if it is in place. text: what is true now, in each case
bool wimMade(RepairSource& source, Progress& progress, const Ask& ask, WimWay way, std::wstring& text) {
    auto& root = source.root();
    const bool had = isThere(root, L"WinSxS.wim");
    try {
        auto made = buildRepairWim(source, progress, way);
        while (!placeRepairWim(source)) {
            if (ask({L"The new WinSxS.wim is ready, but the old one is in use", L"A PC or another program is reading it, or it is write-protected.\n\nRetry: try again now.\nCancel: keep the old one. The new one is thrown away.", true})) continue;
            throw Error("The old one is in use or write-protected, so the new one was thrown away.");
        }
        WIN32_FILE_ATTRIBUTE_DATA a{};
        GetFileAttributesExW(longPath(repairWimPath(root)).c_str(), GetFileExInfoStandard, &a);
        text = std::wstring(made == WimWay::Update ? L"WinSxS.wim is updated, " : L"WinSxS.wim is made, ") + sizeText((uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow) + L". It holds the same files as WinSxS.";
        if (had && made != way) text += L" It was made completely, because updating the old one did not work. The log says why.";
        return true;
    }
    catch (const Cancelled&) { text = L"Making WinSxS.wim was stopped."; }
    catch (const std::exception& e) { text = L"WinSxS.wim: " + wide(e.what()); }
    dropNewWim(root);
    switch (repairWimOf(root).state) {
    case WimState::None: text += L" There is still no WinSxS.wim in this folder."; break;
    case WimState::UpToDate: text += L" The one from before is still there, and up to date."; break;
    case WimState::Old: text += L" The one from before is still there, but older than the source."; break;
    case WimState::Unknown: break;                        // the error is about that
    }
    return false;
}

// Returns false if the user says No. over: also if there was nothing to do, or only the deleting of _removed went wrong
bool keepBuilds(const Order& order, RepairSource& source, Progress& progress, const Ask& ask, std::wstring& done, std::wstring& nothing, bool& over) {
    auto plan = planKeep(indexSource(source, progress), source.history(), source.family(), order.keep);
    std::vector<uint32_t> kept(order.keep.rbegin(), order.keep.rend()), dropped;
    for (auto b : loadedLevels(source.history())) if (!order.keep.contains(b)) dropped.push_back(b);
    Question q;
    for (auto& [build, count] : plan.missing) {
        auto text = L"Build " + std::to_wstring(build) + L" is not complete in this repair source: " + std::to_wstring(count) + L" of the components it had when it was loaded are missing.";
        if (progress.warn) progress.warn(text);
        addLine(q.more, text);
    }
    if (plan.remove.empty() && dropped.empty()) {
        nothing = L"Nothing to clean up: the builds you keep need everything that is there.";
        return over = true;
    }
    auto what = std::to_wstring(plan.remove.size()) + L" component folders (" + sizeText(plan.removeBytes) + L")";
    const bool listOnly = plan.remove.empty();
    q.main = (listOnly ? L"Take " + joined(dropped) + L" off the list of builds?" : L"Remove " + what + L"?") + L" This cannot be undone.";
    addLine(q.more, L"Kept: " + joined(kept) + L".");
    if (!listOnly && !dropped.empty()) addLine(q.more, L"Removed: " + joined(dropped) + L". PCs with these builds may no longer be repairable from this source.");
    addLine(q.more, listOnly ? L"Nothing is deleted from the disk: the other builds need everything that is there." : L"About " + sizeText(plan.keepBytes) + L" stay.");
    if (!order.back.empty()) {
        std::wstring names;
        for (auto& n : order.back) names += (names.empty() ? L"" : L", ") + n;
        addLine(q.more, names + (order.back.size() == 1 ? L" is ticked in the list of patches, so this build is loaded again after the clean-up." : L" are ticked in the list of patches, so these builds are loaded again after the clean-up."));
    }
    if (!ask(q)) return false;
    auto cleaned = [&] { over = true; addLine(done, L"Clean-up: " + (listOnly ? joined(dropped) + (dropped.size() == 1 ? L" is" : L" are") + L" off the list, nothing was deleted from the disk." : what + L" removed.")); };
    try { applyKeep(source, plan, order.keep, progress); }
    catch (...) {
        if (cleanUpOf(source.root()) == CleanUp::Done) cleaned();              // what went wrong is only the deleting of _removed
        throw;
    }
    cleaned();
    return true;
}

}

Opened openFolder(const std::wstring& typed, Progress& progress, const std::function<void(const Opened&)>& found) {
    Opened o;
    o.folder = rootFromChoice(typed);
    if (!hasSource(o.folder)) return found(o), o;
    bool store = isThere(o.folder, L"WinSxS");
    bool begun = begunCleanUp(o.folder);
    RepairSource source(o.folder, progress);
    o.cleaned = carriedOut(source, begun);
    o.problem = wide(source.problem);
    try {
        if (o.problem.empty()) o.familyProblem = wide(oldMayBeGood(source));
        if (o.familyProblem.empty()) o.family = source.family();
    }
    catch (const Error& e) { o.familyProblem = wide(e.what()); }
    try {
        o.rows = source.history().rows();
        o.levels = loadedLevels(source.history());
    }
    catch (const Error& e) {
        o.rows.clear();
        o.listProblem = wide(e.what());
    }
    o.oldStore = isThere(o.folder, L"WinSxS_old");
    o.oldLists = isThere(o.folder, L"builds_old.csv") || isThere(o.folder, L"builds_old");
    o.empty = !o.family && o.problem.empty() && o.familyProblem.empty();
    if (o.empty && !store) { std::error_code none; std::filesystem::remove(longPath(source.winsxs()), none); }     // was made by opening it; only an empty folder can go this way
    found(o);
    if (o.empty || !o.problem.empty()) return o;
    o.wim = repairWimOf(o.folder);
    try {
        o.index = std::make_shared<const SourceIndex>(indexSource(source, progress));
        o.bytes = o.index->otherBytes;
        for (auto& i : o.index->items) o.bytes += i.bytes;
    }
    catch (const Cancelled&) { if (progress.log) progress.log(L"Measuring was stopped. Everything but the sizes is known."); }
    catch (const Error& e) { if (progress.warn) progress.warn(L"The size cannot be told: " + wide(e.what())); }
    return o;
}

void afterOpen(Model& m, const Opened& o) {
    bool other = !NoCaseEqual()(o.folder, m.folder);
    if (o.cleaned) cleanedUp(m);
    bool swapped = std::exchange(m.startedOver, false) || (!other && o.oldStore && !m.oldStore);           // the latter: opening it put the new source of a start over in place
    std::set<uint32_t> off;                               // builds the user has unticked in this source
    if (!other && !swapped) for (auto b : m.levels) if (!m.ticked.contains(b)) off.insert(b);
    if (other || swapped || o.empty != m.empty) m.mode = Mode::AddOnly;
    if (other || swapped || (o.family && m.imageFamily && o.family != m.imageFamily)) forgetImage(m);
    m.folder = o.folder;
    m.unopened = false;
    m.empty = o.empty;
    m.family = o.family;
    rowsRead(m, o.rows, swapped || o.empty);
    m.levels = o.levels;
    m.ticked.clear();
    for (auto b : o.levels) if (!off.contains(b)) m.ticked.insert(b);
    m.problem = o.problem;
    m.familyProblem = o.familyProblem;
    m.listProblem = o.listProblem;
    m.oldStore = o.oldStore;
    m.oldLists = o.oldLists;
    m.measured = !!o.index;
    m.bytes = o.bytes;
    m.wim = o.wim;
}

void afterStart(Model& m, const Result& r) {
    if (r.good) allLoaded(m);
    if (r.cleaned) cleanedUp(m);
    if (r.good || r.askDelete) {                          // pressing Start again must not clean up again
        m.mode = Mode::AddOnly;
        forgetImage(m);
    }
    m.startedOver = r.askDelete;
    if (r.reopen || r.askDelete) m.wim.reset();           // not known until the folder was opened again
    if (!r.waiting.empty()) m.problem = r.waiting;
}

Result runStart(const Order& order, Progress& progress, const Ask& ask, const std::function<void()>& wimBegins) {
    Result r;
    auto files = order.files;
    try {
        size_t n = 0;
        for (auto& f : order.downloads) {
            if (progress.log) progress.log(L"Download " + std::to_wstring(++n) + L" of " + std::to_wstring(order.downloads.size()) + L": " + f.name);
            files.push_back(download(f, order.downloadDir, progress));
        }
        progress.check();
    }
    catch (const Cancelled&) { return {false, L"Stopped", L"The repair source was not changed. A download that had begun goes on from there next time.", false}; }
    catch (const std::exception& e) {
        return {false, L"A download failed", wide(e.what()) + L"\n\nThe repair source was not changed: the work on it begins only when all downloads are there. Press Start to try again.", false};
    }

    std::optional<RepairSource> source;                   // kept until the texts are made: so no other run can change the folder before
    std::optional<std::vector<Row>> before;               // none until the folder is ours: what is new there is not our work
    std::wstring done, nothing;                           // nothing: why there was nothing to clean up
    bool swapped = false, readable = true, some = false;                      // some: something was done
    auto added = [&] {
        auto text = before ? addedSince(*before, order.folder, progress) : L"";
        readable = text.has_value();
        return text.value_or(L"");
    };
    // After a stop or an error: what is true all the same. "Not changed" only if nothing can have been moved
    auto told = [&](std::wstring text) {
        auto part = [&](const std::wstring& s) { if (!s.empty()) text += (text.empty() ? L"" : L"\n\n") + s; };
        auto all = done;
        addLine(all, added());
        std::wstring open;
        if (!readable) open = L"builds.csv cannot be read now, so it is not known which patches or images were loaded.";
        if (source) {
            try { addLine(open, halfDone(*source)); }
            catch (const std::exception& e) { addLine(open, L"It is not known what this folder holds now: " + wide(e.what())); }
        }
        some = !all.empty();
        if (some) part(L"This was done:\n" + all);
        part(open);
        if (some || !open.empty()) return text;
        part(!source ? L"The work on the repair source had not begun." : order.empty ? L"There is still no repair source in this folder." : order.mode == Mode::StartOver ? L"The repair source was not changed. An unfinished new one is not kept." : L"The repair source was not changed.");
        return text;
    };
    try {
        if (!order.empty && !hasSource(order.folder)) return {false, L"Nothing was changed", L"There is no repair source in " + order.folder + L" any more."};
        bool begun = begunCleanUp(order.folder);
        source.emplace(order.folder, progress);
        r.cleaned = carriedOut(*source, begun);
        if (!source->problem.empty()) return {false, L"It could not start", wide(source->problem), true, L"", false, r.cleaned};
        if (source->undone && order.mode == Mode::KeepBuilds)
            return {false, L"An earlier clean-up was undone", L"What it had moved away is back, so this source is bigger than what you saw, and the new clean-up was not started. Look at the new sizes, then press Start again."};
        if (source->resumed) done = source->undone ? L"A clean-up of an earlier run was undone first." : L"What an earlier run had begun was finished first.";
        before = source->history().rows();
        std::string failed;
        if (order.empty) {
            if (source->family()) return {false, L"This folder is not empty any more", L"There is a repair source in it now, made by another run. Nothing was loaded. Look at what it holds now, then choose again."};
            loadFiles({order.image}, *source, progress);
            if (!files.empty()) loadFiles(files, *source, progress);
        }
        else if (order.mode == Mode::StartOver) {
            failed = utf8(buildFresh(*source, {order.image, files}, progress));
            if (!failed.empty() && progress.warn) progress.warn(L"These patches are not in the new source: " + wide(failed));
            auto placed = [&] {
                before.emplace();                         // all of the new source is news
                addLine(done, L"The new source is in place. The old one is kept as WinSxS_old.");
            };
            const std::wstring next = L"The next time this folder is opened, also by starting this program again, ";
            for (;;) {
                std::wstring inUse;
                SwapResult swap{};
                try { swap = swapQuietly(*source, progress, inUse); }
                catch (...) {
                    if (swapOf(order.folder) == Swap::Placed) placed();        // what went wrong is only the deleting of _new
                    throw;
                }
                if (swap == SwapResult::Done) break;
                if (swap == SwapResult::InUse) {
                    if (ask({L"The new source is ready, but the old one is in use", inUse + L"\n\nRetry: try again now.\nCancel: keep using the old source for now. " + next + L"the new one is put in place.", true})) continue;
                    return {false, L"The new source is ready, but not in place", L"The old source stays in use for now. " + next + L"the new one is put in place. Until then nothing here can be changed.", false,
                            L"A new source is ready, but not in place, because the old one was in use. Press Open to put it in place."};
                }
                const std::wstring halfway = L"The new source is not completely in place";
                if (ask({halfway, inUse + L" Some parts of the new source are in place and some are not, because the old ones could not go back either.\n\nRetry: go on now.\nCancel: leave it for now. " + next + L"it goes on.", true})) continue;
                return {false, halfway, L"Nothing is lost: the new source and the old one are both there, but their parts are not all under the right names. PCs may not be able to repair from this folder now. " + next +
                        L"it goes on. Until then, rename and delete nothing in this folder.", false, halfway + L", because files were in use. Press Open to go on. Until then, rename and delete nothing in this folder."};
            }
            placed();
            swapped = true;
        }
        else {
            if (order.mode == Mode::KeepBuilds && !keepBuilds(order, *source, progress, ask, done, nothing, r.cleaned)) {
                addLine(done, L"You answered No, so nothing was removed and nothing was loaded.");
                return {false, L"The clean-up was not started", done, source->resumed || r.cleaned, L"", false, r.cleaned};          // cleaned without resumed: another run did it, while this one waited
            }
            if (order.mode == Mode::KeepBuilds) std::erase_if(*before, [&](const Row& r) { auto level = levelOf(r); return level && !order.keep.contains(level); });      // if it is loaded again, that is news
            if (!files.empty()) loadFiles(files, *source, progress);
        }
        r.good = failed.empty();
        r.main = r.good ? L"Finished" : L"The new source is in place, but without all patches";
        if (!r.good) r.more = told(L"Not in the new source: " + wide(failed));
        else {
            auto news = added();
            r.more = done;
            addLine(r.more, nothing);
            addLine(r.more, !readable ? L"What was loaded is not listed here, because builds.csv cannot be read now." : news.empty() && !files.empty() ? L"Nothing was added: what you chose is loaded already." : news);
        }
        if (order.wim) {
            std::wstring text = L"WinSxS.wim is up to date already.";
            if (repairWimOf(order.folder).state != WimState::UpToDate) {
                if (wimBegins) wimBegins();
                r.noWim = !wimMade(*source, progress, ask, order.wimWay, text);
            }
            if (r.noWim) r.main += r.good ? L", but WinSxS.wim was not made" : L". WinSxS.wim was not made";
            r.more += (r.more.empty() ? L"" : L"\n\n") + text;
        }
    }
    catch (const Cancelled&) { r.main = L"Stopped"; r.more = told(L""); }
    catch (const std::exception& e) { r.more = told(wide(e.what())); r.main = some ? L"Not everything worked" : L"It did not work"; }
    r.askDelete = swapped;
    return r;
}

Result runWim(const std::wstring& folder, Progress& progress, const Ask& ask, WimWay way) {
    const std::wstring notMade = L"WinSxS.wim was not made";
    try {
        if (!hasSource(folder)) return {false, notMade, L"There is no repair source in " + folder + L" any more."};
        bool begun = begunCleanUp(folder);
        RepairSource source(folder, progress);
        if (!source.problem.empty()) return {false, notMade, wide(source.problem)};
        Result r;
        r.reopen = source.resumed;                        // else the source is as it was
        r.cleaned = carriedOut(source, begun);
        r.good = wimMade(source, progress, ask, way, r.more);
        r.main = r.good ? L"Finished" : notMade;
        r.wim = repairWimOf(folder);
        return r;
    }
    catch (const Cancelled&) { return {false, L"Stopped", L"WinSxS.wim was not made: this folder was in use by another run.", false}; }
    catch (const std::exception& e) { return {false, notMade, wide(e.what())}; }
}

Question startOverQuestion(const Order& order) {
    auto names = namesOf(order);
    std::wstring list, with = L"No patch is ticked, so the new source will hold only what is in this image.";
    for (auto& n : names) list += (list.empty() ? L"" : L", ") + n;
    if (!names.empty()) with = L"It is made from this image, with " + std::to_wstring(names.size()) + (names.size() <= 10 ? L" ticked: " + list + L"." : L" ticked patches or images.");
    return {L"Start over from this image?", order.image + L"\n\n" + with + L"\n\nThe new source is built beside the old one. Then it takes the place of the old one, which is kept until you delete it.\n\n"
            L"PCs older than this image may no longer be repairable from the new source. To cover them, choose an image of the oldest build that is still in use, and add the later patches."};
}

Question deleteQuestion(bool store) {
    if (store) return {L"Delete the old source? This cannot be undone.", L"This deletes WinSxS_old, builds_old.csv and builds_old. Keep them until a PC has been repaired from the new source."};
    return {L"Delete the lists of the old source? This cannot be undone.", L"WinSxS_old itself is gone, only builds_old.csv or builds_old is left. If you did not delete WinSxS_old, they may be the right lists of the present source: "
            L"then answer No, and move them somewhere else."};
}

Question closeQuestion(Work work) {
    const wchar_t* files = L"Files that are loaded completely stay. The one in work is left out, or finished if nothing can stop it any more. A download that has begun goes on from there next time.";
    switch (work) {
    case Work::Delete: return {L"Close when this is done?", L"Deleting the old source cannot be stopped any more. The window closes by itself when it is done."};
    case Work::Wait: return {L"Close without deleting?", L"The old source is not being deleted yet. If you close now, nothing is deleted."};
    case Work::StartOver: return {L"Stop and close?", L"If the new source is not complete yet, all that was built of it is thrown away, and the old one stays in use. If it is complete, it is put in place, now or when this folder is opened again. "
                                                      L"A download that has begun goes on from there next time."};
    case Work::Wim: return {L"Stop and close?", L"The new WinSxS.wim is not complete yet and is thrown away. A WinSxS.wim from before stays as it is."};
    case Work::Keep: return {L"Stop and close?", std::wstring(L"A clean-up that has begun is finished first. ") + files};
    case Work::Add: return {L"Stop and close?", files};
    default: return {L"Stop and close?", L"Nothing is lost by this."};
    }
}

Result deleteOldSource(const std::wstring& folder, Progress& progress, const std::function<void()>& begins) {
    bool begun = false;
    try {
        RepairSource source(folder, progress);
        if (!source.problem.empty()) return {false, L"Nothing was deleted", wide(source.problem)};
        deleteOld(source, progress, [&] { begun = true; if (begins) begins(); });
        return {true, L"The old source is deleted", L""};
    }
    catch (const Cancelled&) { return {false, L"Stopped", L"Nothing was deleted."}; }      // it cannot be cancelled once it has begun
    catch (const std::exception& e) { return {false, begun ? L"Not all of the old source could be deleted" : L"Nothing was deleted", wide(e.what())}; }
}

std::optional<uint64_t> freeSpace(const std::wstring& dir) {
    ULARGE_INTEGER free{};
    if (!GetDiskFreeSpaceExW(joinPath(longPath(volumeOf(dir)), L"").c_str(), &free, nullptr, nullptr)) return std::nullopt;
    return free.QuadPart;
}

}
