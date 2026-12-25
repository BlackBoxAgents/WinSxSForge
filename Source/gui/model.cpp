#include "model.h"
#include "cleanup.h"
#include "components.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <regex>

namespace forge {

namespace {

std::wstring lower(std::wstring s) { std::ranges::transform(s, s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); }); return s; }
bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }
std::wstring nameOf(const std::wstring& path) { return path.substr(path.rfind(L'\\') + 1); }

std::wstring kbIn(const std::wstring& name) {             // "windows11.0-kb5043080-x64_1.msu" -> "KB5043080"
    static const std::wregex re(L"kb(\\d{5,8})", std::regex::icase);
    std::wsmatch m;
    return std::regex_search(name, m, re) ? L"KB" + m[1].str() : L"";
}

bool isOld(const Model& m) { return m.oldStore || m.oldLists; }

// The rows of builds.csv that will still be there when the patches are loaded
std::vector<Row> rowsThatCount(const Model& m) {
    auto mode = modeOf(m);
    if (mode == Mode::StartOver) return {};
    auto rows = m.rows;
    if (mode == Mode::KeepBuilds) std::erase_if(rows, [&](const Row& r) { auto level = levelOf(r); return level && !m.ticked.contains(level); });
    return rows;
}

// The catalog lists what a patch needs beside its own file
bool isOwn(const PatchRow& p, size_t file) {
    auto kb = lower(p.entry.kb);
    auto named = [&](const CatalogFile& f) { return !kb.empty() && lower(f.name).find(kb) != std::wstring::npos; };
    return std::ranges::any_of(p.files, named) ? named(p.files[file]) : file + 1 == p.files.size();
}

std::vector<CatalogFile> filesOfKind(const PatchRow& p, bool own) {
    std::vector<CatalogFile> files;
    for (size_t i = 0; i < p.files.size(); i++) if (isOwn(p, i) == own) files.push_back(p.files[i]);
    return files;
}

bool sameFile(const CatalogFile& a, const CatalogFile& b) { return a.sha256.empty() || b.sha256.empty() ? same(a.name, b.name) : a.sha256 == b.sha256; }

// The files of the patch itself, if the catalog has told all their hashes: then these decide what is loaded, else the number or the name
std::vector<CatalogFile> hashed(const PatchRow& p) {
    auto own = filesOfKind(p, true);
    if (std::ranges::any_of(own, [](auto& f) { return f.sha256.empty(); })) own.clear();
    return own;
}

std::vector<Row> rowsOf(const PatchRow& p, std::vector<Row> rows) {
    auto own = hashed(p);
    std::erase_if(rows, [&](const Row& r) {
        if (!own.empty()) return std::ranges::none_of(own, [&](auto& f) { return same(r.id, wide(f.sha256)); });
        return (p.entry.kb.empty() || !same(r.edition, p.entry.kb)) && (p.localFile.empty() || !same(r.source, p.localFile));
    });
    return rows;
}

std::wstring loadedAt(const PatchRow& p, const std::vector<Row>& rows) {
    auto its = rowsOf(p, rows);
    return its.empty() ? L"" : its.back().loaded.empty() ? L"?" : its.back().loaded;
}

void markLoaded(PatchRow& p, const std::vector<Row>& rows) {
    p.loadedOn = loadedAt(p, rows).substr(0, 10);
    p.certain = p.again = false;
    auto own = hashed(p);
    if (own.empty() || p.loadedOn.empty()) return;
    p.certain = std::ranges::all_of(own, [&](auto& f) { return isLoadedIn(rows, wide(f.sha256)); });
    if (!p.certain) { p.loadedOn.clear(); p.again = true; }
}

bool fromCatalog(const PatchRow& p) { return p.localFile.empty() && !p.needed; }

// Also if its build came with an image, or has gone since: only the user brings it back
bool wasHere(const Model& m, const PatchRow& p) {
    return !rowsOf(p, m.seen).empty() || (p.entry.ubr && std::ranges::any_of(m.seen, [&](auto& r) { return levelOf(r) == p.entry.ubr; }));
}

// What the rules tick: all that is newer than the image, or than the source. While builds are chosen to go, also they count: else their patches would be loaded anew
void tickByRules(const Model& m, PatchRow& p) {
    bool fresh = modeOf(m) == Mode::StartOver;
    auto rows = fresh ? std::vector<Row>{} : m.rows;
    uint32_t newest = fresh ? m.imageLevel : 0;
    for (auto& r : rows) newest = std::max(newest, levelOf(r));
    auto there = p;
    markLoaded(there, rows);
    p.automatic = there.loadedOn.empty() && !p.entry.preview && (p.entry.dotnet || p.entry.ubr > newest);
}

// The title names the version it is for. One family of versions shares its patches
bool isForOtherWindows(const PatchRow& p, uint32_t family) {
    static const std::wregex version(L"\\b\\d\\dH\\d\\b");
    auto& known = versionsOfFamily(family);
    bool named = false;
    for (std::wsregex_iterator it(p.entry.title.begin(), p.entry.title.end(), version), end; it != end; ++it) {
        if (std::ranges::count(known, it->str())) return false;
        named = true;
    }
    return named && !known.empty();
}

std::wstring keyOf(const CatalogFile& f) { return f.sha256.empty() ? lower(f.name) : wide(f.sha256); }

}

Mode modeOf(const Model& m) { return m.empty ? Mode::StartOver : m.mode; }

uint32_t searchFamily(const Model& m) { return !m.empty && m.family ? m.family : m.imageFamily; }

bool waitsForFiles(const PatchRow& p) { return p.ticked && p.localFile.empty() && p.files.empty(); }

View viewOf(const Model& m) {
    View v;
    if (m.busy) return v.why = L"Working...", v;
    auto family = searchFamily(m);
    if (m.unopened || m.folder.empty()) v.whyMonth = L"To search by month, open the folder of the repair source first. A KB number can always be searched.";
    else if (!m.empty && !family && (!m.problem.empty() || isOld(m))) v.whyMonth = L"Searching by month is not possible: it is not known which Windows this source is for, see above. Search by KB number, or add files.";
    else if (!family) v.whyMonth = L"To search by month, choose the ISO or WIM to start from first: it tells which Windows this is. A KB number can always be searched.";
    else if (versionsOfFamily(family).empty()) v.whyMonth = L"Searching by month is not possible: no version name is known for Windows family " + std::to_wstring(family) + L". Search by KB number, or add files.";
    v.month = v.whyMonth.empty();

    if (m.unopened) return v.why = L"Press Open to look at this folder first.", v;
    if (m.folder.empty()) return v.why = L"Choose the folder of the repair source first.", v;
    if (!m.problem.empty()) return v.why = L"Nothing can be changed until the problem above is solved.", v;

    v.deleteOld = isOld(m) && !m.empty && m.familyProblem.empty();
    v.addOnly = v.wim = !m.empty && m.familyProblem.empty();
    if (!m.listProblem.empty()) v.whyKeep = L"builds.csv cannot be read, see above.";
    else if (!m.empty && m.levels.empty()) v.whyKeep = L"builds.csv lists no builds.";
    v.keep = v.addOnly && v.whyKeep.empty();
    if (!m.empty && m.oldStore) v.whyStartOver = m.familyProblem.empty() ? L"Delete the old source first, with the button below." : L"The old source may be the good one, see above.";
    else if (!m.empty && m.oldLists) v.whyStartOver = L"builds_old.csv or builds_old is left. Move it somewhere else first.";
    v.startOver = v.whyStartOver.empty();

    auto mode = modeOf(m);
    auto order = orderOf(m);
    if (mode == Mode::StartOver) {
        if (!v.startOver) v.why = m.oldStore ? L"An old source is still there from the last start over." : L"The lists of an old source are still there from the last start over.";
        else if (m.image.empty()) v.why = L"Choose an ISO, WIM or ESD to start from.";
    }
    else if (!v.addOnly) v.why = m.oldStore ? L"This source cannot be used, but the old one may be good, see above." : L"It is not clear which Windows this source is for, see above. Press Open to look again, or start over.";
    else if (mode == Mode::KeepBuilds && !v.keep) v.why = v.whyKeep;
    else if (mode == Mode::KeepBuilds && order.keep.empty()) v.why = L"Tick at least one build to keep.";
    if (!m.listProblem.empty()) v.why = L"builds.csv cannot be read, see above. Solve that, then press Open.";      // every Start reads it first
    if (v.why.empty() && std::ranges::any_of(m.patches, waitsForFiles)) v.why = L"Asking the catalog which files the ticked patches need...";
    if (v.why.empty() && mode == Mode::AddOnly && order.downloads.empty() && order.files.empty()) v.why = L"Tick a patch or add a file first.";
    v.start = v.why.empty();
    return v;
}

void refresh(Model& m) {
    auto rows = rowsThatCount(m);
    std::erase_if(m.patches, [](auto& p) { return p.needed; });
    auto basis = modeOf(m) != Mode::StartOver ? L"source " + m.folder : m.image.empty() ? m.tickedFor : L"image " + m.image;
    if (basis != m.tickedFor) for (auto& p : m.patches) if (fromCatalog(p)) tickByRules(m, p);
    m.tickedFor = basis;
    for (auto& p : m.patches) {
        markLoaded(p, rows);
        bool catalog = fromCatalog(p);
        if (modeOf(m) != Mode::StartOver && wasHere(m, p)) p.automatic = false;
        p.otherWindows = catalog && isForOtherWindows(p, searchFamily(m));
        p.onDisk = catalog && !p.entry.kb.empty() && std::ranges::any_of(m.patches, [&](auto& other) { return !other.localFile.empty() && other.byHand.value_or(false) && same(other.entry.kb, p.entry.kb); });
        p.ticked = p.byHand.value_or(p.automatic && !p.onDisk) && !p.certain && !p.otherWindows;      // certain: not downloaded for nothing
    }

    std::vector<PatchRow> needed;
    for (auto& p : m.patches) {
        if (!p.ticked) continue;
        for (auto& f : filesOfKind(p, false)) {
            if (!f.sha256.empty() && isLoadedIn(rows, wide(f.sha256))) continue;
            bool comes = std::ranges::any_of(m.patches, [&](const PatchRow& other) {
                return other.ticked && (!other.localFile.empty() ? same(nameOf(other.localFile), f.name) : std::ranges::any_of(filesOfKind(other, true), [&](auto& o) { return sameFile(o, f); }));
            });
            if (comes || std::ranges::any_of(needed, [&](auto& n) { return sameFile(n.files[0], f); })) continue;
            PatchRow row;
            row.entry.kb = kbIn(f.name);
            row.files = {f};
            row.needed = true;
            markLoaded(row, rows);                        // it may be there with files left out
            row.ticked = !m.unwanted.contains(keyOf(f));
            needed.push_back(std::move(row));
        }
    }
    for (auto& n : needed) m.patches.push_back(std::move(n));
}

void tick(Model& m, size_t row, bool on) {
    auto& p = m.patches.at(row);
    p.ticked = on;
    if (!p.needed) p.byHand = on;
    else if (on) m.unwanted.erase(keyOf(p.files[0]));
    else m.unwanted.insert(keyOf(p.files[0]));
}

// The tick is used up. A patch from the catalog goes back to the rules: a new source, to start over with, may need it
static void untickLoaded(PatchRow& p) {
    if (!p.localFile.empty()) p.byHand = false;
    else if (p.byHand.value_or(false)) p.byHand.reset();
}

void allLoaded(Model& m) {
    for (auto& p : m.patches) if (p.ticked) untickLoaded(p), p.automatic = false;                         // builds.csv, which says it too, is read after this
}

void rowsRead(Model& m, std::vector<Row> rows, bool otherSource) {
    for (auto& p : m.patches) if (auto at = loadedAt(p, rows); !at.empty() && at != loadedAt(p, m.rows)) untickLoaded(p);
    if (otherSource) {
        m.seen.clear();
        m.tickedFor.clear();                              // what is new was worked out for the source before
    }
    for (auto& r : rows) if (std::ranges::none_of(m.seen, [&](auto& s) { return same(s.id, r.id) && same(s.build, r.build); })) m.seen.push_back(r);
    m.rows = std::move(rows);
}

void cleanedUp(Model& m) {
    if (modeOf(m) == Mode::KeepBuilds) {
        m.rows = rowsThatCount(m);                        // so a patch that was loaded again counts as new, also within the same minute
        m.mode = Mode::AddOnly;
    }
    std::erase_if(m.levels, [&](uint32_t b) { return !m.ticked.contains(b); });
}

void forgetImage(Model& m) {
    m.image.clear();
    m.imageFamily = m.imageLevel = 0;
}

void otherFolder(Model& m) {
    if (!m.folder.empty()) {
        for (auto& p : m.patches) p.byHand = p.localFile.empty() ? std::nullopt : std::optional(false);
        m.unwanted.clear();
    }
    m.folder.clear(); m.problem.clear(); m.familyProblem.clear(); m.listProblem.clear();
    m.rows.clear(); m.seen.clear(); m.levels.clear(); m.ticked.clear();
    m.family = 0;
    m.wim.reset();
    m.empty = m.unopened = true;
    m.measured = m.oldStore = m.oldLists = false;
}

std::wstring untickWaiting(Model& m) {
    std::wstring names;
    for (auto& p : m.patches) {
        if (!waitsForFiles(p)) continue;
        names += (names.empty() ? L"" : L", ") + p.entry.kb;
        p.ticked = false;
        p.byHand = false;
    }
    return names;
}

void addFound(Model& m, std::vector<CatalogEntry> found) {
    std::vector<PatchRow> before;
    for (auto& p : m.patches) if (fromCatalog(p) && !p.ticked) before.push_back(p);
    std::erase_if(m.patches, [](auto& p) { return fromCatalog(p) && !p.ticked; });
    for (auto& e : found) {
        if (std::ranges::any_of(m.patches, [&](auto& p) { return fromCatalog(p) && p.entry.kb == e.kb; })) continue;
        PatchRow p;
        p.entry = std::move(e);
        tickByRules(m, p);
        if (auto old = std::ranges::find_if(before, [&](auto& b) { return b.entry.kb == p.entry.kb; }); old != before.end()) p.byHand = old->byHand;
        m.patches.push_back(std::move(p));
    }
    auto key = [](const PatchRow& p) { return std::tuple(p.localFile.empty(), p.entry.date, p.entry.ubr, p.entry.kb); };
    std::ranges::stable_sort(m.patches, [&](auto& a, auto& b) { return a.localFile.empty() && key(a) > key(b); });
    refresh(m);
}

void addLocal(Model& m, const std::vector<std::wstring>& files) {
    for (auto& f : files) {
        auto there = std::ranges::find_if(m.patches, [&](auto& p) { return !p.localFile.empty() && same(p.localFile, f); });
        if (there != m.patches.end()) { there->byHand = true; continue; }
        PatchRow p;
        p.localFile = f;
        p.entry.kb = kbIn(nameOf(f));
        p.byHand = true;                                  // stays, also if it is loaded already
        m.patches.push_back(std::move(p));
    }
    refresh(m);
}

void applyFiles(Model& m, size_t row, std::vector<CatalogFile> files) {
    m.patches.at(row).files = std::move(files);
    refresh(m);
}

Order orderOf(const Model& m) {
    Order o{m.folder, downloadDirOf(m), L"", modeOf(m), m.empty};
    o.wim = m.wimAfter;
    o.wimWay = m.wimWay;
    if (o.mode == Mode::StartOver) o.image = m.image;
    if (o.mode == Mode::KeepBuilds) o.keep = m.ticked;
    for (auto& p : m.patches) {
        if (!p.ticked) continue;
        if (o.mode == Mode::KeepBuilds) {
            std::set<uint32_t, std::greater<>> its;       // its builds. One that came with an image has no row of the patch
            if (fromCatalog(p)) its.insert(p.entry.ubr);
            for (auto& r : rowsOf(p, m.rows)) its.insert(levelOf(r));
            for (auto b : its) if (std::ranges::count(m.levels, b) && !m.ticked.contains(b))
                o.back.push_back((!p.entry.kb.empty() ? p.entry.kb : p.localFile.empty() ? p.files.at(0).name : nameOf(p.localFile)) + L" (build " + std::to_wstring(b) + L")");
        }
        if (!p.localFile.empty()) o.files.push_back(p.localFile);
        else for (auto& f : p.needed ? p.files : filesOfKind(p, true))
            if (std::ranges::none_of(o.downloads, [&](auto& d) { return sameFile(d, f); })) o.downloads.push_back(f);
    }
    return o;
}

std::wstring downloadDirOf(const Model& m) { return !m.downloadDir.empty() || m.folder.empty() ? m.downloadDir : joinPath(m.folder, L"Patches"); }

std::wstring downloadText(const Model& m) {
    uint64_t bytes = 0;
    size_t count = 0, unknown = 0;
    for (auto& p : m.patches) {
        if (!p.ticked || !p.localFile.empty()) continue;
        count++;
        if (p.needed) continue;                           // the catalog counts it in the size of the patch that needs it
        bytes += p.entry.size;
        unknown += !p.entry.size;
    }
    if (!count) return L"";
    auto text = L"To download: " + std::to_wstring(count) + (count == 1 ? L" patch, " : L" patches, ");
    if (!bytes) return text + L"size not known.";
    text += L"up to " + sizeText(bytes) + (unknown ? L" plus " + std::to_wstring(unknown) + L" of unknown size." : L".");
    if (m.free && *m.free < bytes) text += L" Only " + sizeText(*m.free) + L" are free on that disk.";
    return text;
}

std::vector<std::wstring> namesOf(const Order& o) {
    std::vector<std::wstring> names;
    auto add = [&](const std::wstring& file) {
        auto kb = kbIn(file), name = kb.empty() ? file : kb;
        if (std::ranges::none_of(names, [&](auto& n) { return same(n, name); })) names.push_back(name);
    };
    for (auto& f : o.downloads) add(f.name);
    for (auto& f : o.files) add(nameOf(f));
    return names;
}

std::wstring dismCommand(const std::wstring& folder) { return L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"" + joinPath(folder, L"WinSxS") + L"\" /LimitAccess"; }

std::wstring dismWimCommand(const std::wstring& folder) { return L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"wim:" + repairWimPath(folder) + L":1\" /LimitAccess"; }

std::wstring dismUsbCommand(bool wim) {
    std::wstring name = wim ? L"WinSxS.wim" : L"WinSxS", there = wim ? L"%d:\\WinSxS.wim" : L"%d:\\WinSxS\\Manifests", source = wim ? L"wim:%d:\\WinSxS.wim:1" : L"%d:\\WinSxS";
    // From the last letter: a USB drive comes after the disks of the PC. Only the first one found is used
    return L"cmd /c \"(for %d in (Z Y X W V U T S R Q P O N M L K J I H G F E D) do @if exist " + there + L" (DISM /Online /Cleanup-Image /RestoreHealth /Source:" + source + L" /LimitAccess & exit)) & echo No " + name + L" was found at the top of any drive.\"";
}

std::wstring shareFrom(const std::wstring& typed) {
    if (std::ranges::all_of(typed, iswspace)) return L"";
    auto root = rootFromChoice(typed);
    auto server = root.starts_with(L"\\\\") ? root.find(L'\\', 2) : root.npos;
    if (server == root.npos || server + 1 == root.size()) throw Error("Type the path of a share, such as \\\\server\\share\\RepairSource.");
    return root;
}

bool hasWim(const Model& m) { return m.wim && (m.wim->state == WimState::UpToDate || m.wim->state == WimState::Old); }

std::wstring wimText(const Model& m) {
    if (m.empty || !m.wim) return L"";
    switch (m.wim->state) {
    case WimState::None: return L"not made yet";
    case WimState::UpToDate: return L"made " + m.wim->made + L", up to date";
    case WimState::Old: return L"made " + m.wim->made + L", older than the source";
    default: return L"not from this program, or cannot be read";
    }
}

std::wstring sizeText(uint64_t bytes) {
    wchar_t text[48];
    double gb = bytes / 1073741824.0;
    if (gb >= 10) swprintf(text, std::size(text), L"%.0f GB", gb);
    else if (gb >= 1) swprintf(text, std::size(text), L"%.1f GB", gb);
    else if (bytes >= 1 << 20) swprintf(text, std::size(text), L"%.0f MB", bytes / 1048576.0);
    else swprintf(text, std::size(text), L"%llu KB", (unsigned long long)(bytes + 1023) / 1024);
    return text;
}

std::wstring describe(const Model& m) {
    if (m.folder.empty()) return L"";
    if (m.empty) return L"There is no repair source in this folder yet. To make one, choose an ISO or WIM under What to do.";
    std::wstring text, names;
    for (auto& v : versionsOfFamily(m.family)) names += (names.empty() ? L"" : L"/") + v;
    text = !names.empty() ? L"Windows " + names : m.family ? L"Windows family " + std::to_wstring(m.family) : L"Windows version unknown";
    text += L" - " + (m.measured ? sizeText(m.bytes) : m.measuring ? L"measuring..." : L"size not measured");
    return text + L" - " + (!m.listProblem.empty() ? L"the builds cannot be read" : m.levels.empty() ? L"no builds listed" : L"newest build " + std::to_wstring(m.levels.front()));
}

std::wstring titleOf(const PatchRow& p) {
    if (!p.localFile.empty()) return nameOf(p.localFile);
    if (p.needed) return (p.entry.kb.empty() ? p.files.at(0).name : p.entry.kb) + L" (needed by the patches above)";
    // The number and the build have their own columns. Left out is what all rows share, so that the column shows the version
    static const std::wregex shared(L" for Windows 1[01]| for x64(-based Systems)?| [Vv]ersion(?= \\d\\dH\\d)| Framework 3\\.5( and [0-9.]+)?");
    return std::regex_replace(p.entry.title.substr(0, p.entry.title.find(L" (KB")), shared, L"");
}

std::wstring stateOf(const PatchRow& p) {
    if (!p.loadedOn.empty()) return L"loaded " + p.loadedOn;
    if (p.again) return L"loaded, but files were left out";
    if (p.otherWindows) return L"for another Windows version";
    if (waitsForFiles(p)) return L"asking the catalog...";
    if (p.onDisk && !p.ticked) return L"added from disk";
    return !p.localFile.empty() ? L"file on disk" : p.entry.preview ? L"preview" : L"not loaded";
}

std::wstring stepText(const std::wstring& what, uint64_t done, uint64_t total) {
    bool path = what.find(L'\\') != what.npos, bytes = path || what.ends_with(L".msu") || what.ends_with(L".cab");
    bool work = what == L"Extracting" || what == L"Compressing" || what == L"Checking the WIM" || what == L"Copying" || what == L"Comparing";
    static const std::wregex hash(L"_[0-9a-f]{40}(?=\\.)", std::regex::icase);               // at the end of the names in the catalog; it tells nobody anything
    auto text = path ? L"Checking " + nameOf(what) : bytes ? L"Downloading " + what : what;
    text = std::regex_replace(text, hash, L"");
    if (!total) return text;
    return text + L": " + (bytes || work ? sizeText(done) + L" of " + sizeText(total) : std::to_wstring(done) + L" of " + std::to_wstring(total));
}

std::wstring forWindow(std::wstring text) {
    const std::wstring console = L" (Ctrl+C to cancel)";
    if (auto at = text.find(console); at != text.npos) text.erase(at, console.size());
    std::wstring out;
    for (auto c : text) if (c != L'\r') out += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    return out;
}

std::wstring settingsDir() {
    wchar_t dir[32768];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, (DWORD)std::size(dir));
    return n && n < std::size(dir) ? joinPath(dir, L"WinSxSForge") : L"";
}

std::wstring loadSetting(const wchar_t* name) {
    std::wstring value(32768, L'\0');
    value.resize(GetPrivateProfileStringW(L"WinSxSForge", name, L"", value.data(), (DWORD)value.size(), joinPath(settingsDir(), L"settings.ini").c_str()));
    return value;
}

bool saveSetting(const wchar_t* name, const std::wstring& value) {
    auto dir = settingsDir(), file = joinPath(dir, L"settings.ini");
    if (dir.empty()) return false;
    try {
        std::filesystem::create_directories(dir);
        // Windows writes Unicode into this file only if it begins as UTF-16
        if (!std::filesystem::exists(file) || firstBytes(file).substr(0, 2) != "\xFF\xFE") writeFile(file, std::vector<uint8_t>{0xFF, 0xFE});
    }
    catch (const std::exception&) { return false; }
    return WritePrivateProfileStringW(L"WinSxSForge", name, value.empty() ? nullptr : (L"\"" + value + L"\"").c_str(), file.c_str());    // quotes keep blanks at the ends
}

}
