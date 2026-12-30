#include "flow.h"
#include "components.h"
#include "folder.h"
#include "model.h"
#include "source.h"
#include "wimbuild.h"
#include "wimlist.h"
#include <algorithm>
#include <regex>
#include <cwctype>
#include <map>
#include <tuple>

namespace forge {

namespace {

bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }

std::wstring lower(std::wstring s) { std::ranges::transform(s, s.begin(), towlower); return s; }

std::wstring trimmed(std::wstring s) {
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    while (!s.empty() && iswspace(s.front())) s.erase(0, 1);
    return s;
}

const wchar_t* const kMonths[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
std::wstring dayAndMonth(int day, int month) { return std::to_wstring(day) + L" " + kMonths[std::clamp(month, 1, 12) - 1]; }

int numberFrom(const wchar_t* name, std::initializer_list<int> allowed) {      // the first one is the default
    auto text = loadSetting(name);
    int n = text.empty() ? -1 : _wtoi(text.c_str());
    return std::ranges::find(allowed, n) == allowed.end() ? *allowed.begin() : n;
}

bool isCheckpoint(const std::wstring& file) { return lower(fileOf(file)).find(lower(kCheckpointKb)) != std::wstring::npos; }        // by its name

const std::wstring kDownloads = L"Downloads";
std::wstring defaultFolder(const std::wstring& name) {
    wchar_t drive[MAX_PATH] = L"";
    DWORD n = GetEnvironmentVariableW(L"SystemDrive", drive, MAX_PATH);
    return std::wstring(n && n < MAX_PATH ? drive : L"C:") + (name == kDownloads ? L"\\Temp" : L"") + L"\\WinSxSForge\\" + name;          // as the owner wants it
}

// "D:" or "\\server\share". shortcut: a disk that is mounted in a folder counts as the one around it, ask volumeOf() if that ever matters
std::wstring diskOf(const std::wstring& path) {
    if (!path.starts_with(L"\\\\")) return path.substr(0, 2);
    auto share = path.find(L'\\', path.find(L'\\', 2) + 1);
    return path.substr(0, share);
}

std::wstring gbExact(uint64_t bytes) {
    if (!bytes) return L"";
    if (bytes < 1ull << 30) return mbText(bytes) + L" MB";
    wchar_t text[32];
    swprintf(text, std::size(text), L"%.1f GB", bytes / 1073741824.0);
    return text;
}

bool isSplit(const ImageRow& i) { return !i.file.iso && i.file.inside.ends_with(L" parts)"); }

const wchar_t* textOf(PackageState s) {
    switch (s) {
    case PackageState::Staged: return L"Staged";
    case PackageState::Superseded: return L"Superseded";
    case PackageState::Installed: return L"Installed";
    default: return L"Other";
    }
}

}

// ---------------------------------------------------------------- What is remembered

Choices defaultChoices() {
    Choices c;
    c.work = defaultFolder(L"Work"), c.downloads = defaultFolder(kDownloads), c.saveIn = defaultFolder(L"WIM");
    return c;
}

Choices loadChoices() {
    const auto own = defaultChoices();
    auto c = own;
    auto folder = [](const wchar_t* setting, std::wstring& to) { if (auto f = loadSetting(setting); folderProblem(f).empty()) to = f; };
    // Not "Downloads" and "Folder": up to 0.9.2 those could be folders of a repair source, and files are deleted here
    folder(L"WorkFolder", c.work);
    folder(L"DownloadsFolder", c.downloads);
    folder(L"SaveIn", c.saveIn);
    try { (void)rootFromChoice(c.work); }
    catch (const Error&) { c.work = own.work; }
    if (same(c.work, c.downloads)) c.downloads = own.downloads;
    c.proxy = loadSetting(L"Proxy");
    c.keepDays = numberFrom(L"KeepDays", {30, 60, 0});
    c.downloadDays = numberFrom(L"DownloadDays", {0, 30, 90});
    c.months = numberFrom(L"DownloadMonths", {kDefaultMonths, 3, 12});
    if (auto parts = loadSetting(L"NameParts"); !parts.empty()) {
        auto has = [&](const wchar_t* part) { return parts.find(part) != parts.npos; };
        c.naming = {loadSetting(L"Name"), has(L"display") || has(L"build") ? VersionPart::Display : VersionPart::None, has(L"edition"),
                    has(L"mm-yy") ? DatePart::MonthYear : has(L"mm-dd-yy") ? DatePart::MonthDayYear : DatePart::None};
    }
    auto target = loadSetting(L"CopyTo");
    c.target = target == L"folder" ? Target::Folder : target == L"usb" ? Target::Usb : Target::Share;
    c.share = loadSetting(L"CopyShare");
    c.folder = loadSetting(L"CopyFolder");
    for (auto kind : {Target::Share, Target::Folder}) for (auto family : kFamilies) {
        const auto key = placeKey(kind, family), dir = loadSetting(key.c_str());
        if (targetProblem(kind, dir).empty()) c.always[{kind, family}] = {dir, loadSetting((key + L"List").c_str()) == L"1", 0, L"", loadSetting((key + L"Retire").c_str()) == L"1", loadSetting((key + L"Winpe").c_str()) == L"1"};
    }
    for (auto family : kFamilies) {                       // "1A2B3C4D REPAIR": without a drive there is no place; without a folder it is the top
        const auto key = placeKey(Target::Usb, family), dir = loadSetting(key.c_str()), drive = loadSetting((key + L"Drive").c_str());
        if (drive.size() < 8 || (drive.size() > 8 && drive[8] != L' ') || !std::all_of(drive.begin(), drive.begin() + 8, iswxdigit)) continue;
        const auto serial = (uint32_t)wcstoul(drive.substr(0, 8).c_str(), nullptr, 16);
        if (serial && dir == onDrive(dir, L"") && targetProblem(Target::Usb, joinPath(L"X:\\", dir)).empty()) c.always[{Target::Usb, family}] = {dir, loadSetting((key + L"List").c_str()) == L"1", serial, drive.size() > 9 ? drive.substr(9) : L"", loadSetting((key + L"Retire").c_str()) == L"1", loadSetting((key + L"Winpe").c_str()) == L"1"};
    }
    return c;
}

std::wstring ownFolderOf(const std::wstring& path) {
    for (auto& name : {std::wstring(L"Work"), kDownloads, std::wstring(L"WIM")}) if (same(path, defaultFolder(name))) return folderOf(path);
    return L"";
}

std::vector<std::wstring> guardOwn(const std::vector<std::wstring>& used, Progress& progress) {
    static std::map<std::wstring, KeptHandle> held;       // until the program ends, so that nobody can put another folder there
    static std::vector<std::wstring> warned;              // it is said only once, when the rights are set
    const auto old = progress.warn;
    struct Restore { Progress& p; const decltype(p.warn)& warn; ~Restore() { p.warn = warn; } } restore{progress, old};
    progress.warn = [&](const std::wstring& text) { warned.push_back(text); if (old) old(text); };
    for (auto& path : used) if (auto own = ownFolderOf(path); !own.empty() && !held.contains(own)) held[own] = guardFolder(own, progress);
    return warned;
}

bool saveChoices(const Choices& c) {
    std::wstring parts = L"name";                         // never empty: that would mean that nothing was chosen yet
    if (c.naming.version != VersionPart::None) parts += L",display";
    if (c.naming.edition) parts += L",edition";
    if (c.naming.date != DatePart::None) parts += c.naming.date == DatePart::MonthYear ? L",mm-yy" : L",mm-dd-yy";
    bool ok = true;
    for (auto& [name, value] : std::initializer_list<std::pair<const wchar_t*, std::wstring>>{{L"WorkFolder", c.work}, {L"DownloadsFolder", c.downloads}, {L"SaveIn", c.saveIn}, {L"Proxy", c.proxy},
            {L"KeepDays", std::to_wstring(c.keepDays)}, {L"DownloadDays", std::to_wstring(c.downloadDays)}, {L"DownloadMonths", std::to_wstring(c.months)}, {L"Name", c.naming.name}, {L"NameParts", parts},
            {L"CopyTo", c.target == Target::Share ? L"share" : c.target == Target::Folder ? L"folder" : L"usb"}, {L"CopyShare", c.share}, {L"CopyFolder", c.folder}})
        ok = saveSetting(name, value) && ok;
    for (auto kind : {Target::Share, Target::Folder, Target::Usb}) for (auto family : kFamilies) {              // one that was forgotten is deleted
        const auto key = placeKey(kind, family);
        const auto at = c.always.find({kind, family});
        const auto place = at == c.always.end() ? Place() : at->second;
        ok = saveSetting(key.c_str(), place.dir) && saveSetting((key + L"List").c_str(), place.list ? L"1" : L"") &&
            saveSetting((key + L"Retire").c_str(), place.retire ? L"1" : L"") && saveSetting((key + L"Winpe").c_str(), place.winpeScript ? L"1" : L"") && ok;
        wchar_t serial[16];
        swprintf(serial, std::size(serial), L"%08X", place.serial);
        if (kind == Target::Usb) ok = saveSetting((key + L"Drive").c_str(), place.serial ? serial + (place.label.empty() ? L"" : L" " + place.label) : L"") && ok;
    }
    return ok;
}

std::string loadList(const wchar_t* name) {
    const auto file = joinPath(settingsDir(), name);
    if (settingsDir().empty() || !present(file)) return "";
    const auto bytes = readFile(file);
    return {bytes.begin(), bytes.end()};
}

void saveList(const wchar_t* name, std::string_view text) {
    if (settingsDir().empty()) return;
    makeDirs(settingsDir());
    const auto file = joinPath(settingsDir(), name), temp = file + kPart;
    writeFlushed(temp, text);
    if (auto error = moveFile(temp, file, MOVEFILE_REPLACE_EXISTING)) throw Error(errorText("Cannot write", file, error));
}

std::wstring settingsProblem(const Choices& c) {
    if (auto why = folderProblem(c.work); !why.empty()) return L"Work folder: " + why;
    if (auto why = folderProblem(c.downloads); !why.empty()) return L"Downloads folder: " + why;
    try { (void)rootFromChoice(c.work); }                 // nothing below Windows
    catch (const Error& e) { return L"Work folder: " + wide(e.what()); }
    if (same(c.work, c.downloads)) return L"The work folder and the downloads folder must be two folders.";
    if (c.proxy.find(L'@') != c.proxy.npos) return L"Proxy: type only its address, such as proxy:8080. A user name and a password cannot be used.";
    if (std::ranges::any_of(c.proxy, [](wchar_t x) { return iswspace(x) || x == L'"' || x == L';'; })) return L"Proxy: type its address, such as proxy:8080.";
    return L"";
}

std::wstring dateText(DatePart part, const SYSTEMTIME& t) {
    wchar_t text[32] = L"";
    if (part == DatePart::MonthYear) swprintf(text, std::size(text), L"%02d-%02d", t.wMonth, t.wYear % 100);
    if (part == DatePart::MonthDayYear) swprintf(text, std::size(text), L"%02d-%02d-%02d", t.wMonth, t.wDay, t.wYear % 100);
    return text;
}

std::wstring windowsPart(const Edition& e) {              // with Windows itself: 22H2 is a version of both
    const auto version = versionOf(e);
    return (e.build >= 22000 ? L"Win11" : L"Win10") + (version.empty() ? L"" : L"-" + version);
}

std::wstring wimName(const Naming& n, const Edition& e, const SYSTEMTIME& now) {
    std::wstring name;
    for (auto& part : {trimmed(n.name), n.version == VersionPart::Display ? windowsPart(e) : L"", n.edition ? shortEdition(e) : L"", dateText(n.date, now)})
        if (!part.empty()) name += (name.empty() ? L"" : L"_") + part;
    return name + L".wim";
}

std::wstring nameProblem(const std::wstring& file) {
    auto stem = file.substr(0, file.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.pop_back();
    if (file.empty() || trimmed(file.substr(0, file.rfind(L'.'))).empty() || file == L"..") return L"Type a name.";
    if (std::ranges::any_of(file, [](wchar_t c) { return c < 32 || wcschr(L"\\/:*?\"<>|", c); })) return L"A name cannot have any of these characters: \\ / : * ? \" < > |";
    if (file.back() == L'.' || file.back() == L' ') return L"A name cannot end with a dot or a blank.";
    if (file.size() > 250) return L"This name is too long.";
    static const std::set<std::wstring> devices{L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    std::ranges::transform(stem, stem.begin(), towupper);
    if (devices.contains(stem) || (stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) && iswdigit(stem[3]))) return L"Windows keeps the name " + stem + L" for itself. Type another one.";
    return L"";
}

std::wstring folderProblem(const std::wstring& folder) {
    const bool share = folder.starts_with(L"\\\\"), drive = folder.size() >= 3 && iswalpha(folder[0]) && folder[1] == L':' && folder[2] == L'\\';
    if (!share && !drive) return L"Type the whole path, such as D:\\RepairWim or \\\\server\\share\\RepairWim.";
    int parts = 0;
    for (size_t at = share ? 2 : 3; at < folder.size();) {
        auto end = std::min(folder.find(L'\\', at), folder.size());
        if (auto why = nameProblem(folder.substr(at, end - at)); !why.empty()) return end == at ? L"This path has two \\ in a row." : why;
        at = end + 1;
        parts++;
    }
    return share && parts < 2 ? L"Type the server and the share, such as \\\\server\\share." : L"";
}

std::wstring cleanFolder(std::wstring s) {
    std::erase(s, L'"');
    s = trimmed(s);
    std::ranges::replace(s, L'/', L'\\');
    while (s.size() > 1 && s.back() == L'\\') s.pop_back();
    if (s.size() == 2 && s[1] == L':') s += L'\\';
    return s;
}

// ---------------------------------------------------------------- Home

std::vector<HomeRow> homeRows(const Home& home, const SYSTEMTIME& now) {
    struct Entry { int group; uint32_t build; std::wstring windows, version, folder; bool single; size_t image; };
    std::vector<Entry> entries;
    const auto wanted = lower(trimmed(home.filter));
    for (size_t i = 0; i < home.images.size(); i++) {
        auto& image = home.images[i];
        Entry e{0, 0, L"", L"", image.dir.empty() ? folderOf(image.path) : image.dir, image.dir.empty(), i};
        if (image.state == ReadState::Ready && !image.file.editions.empty()) {
            auto& first = image.file.editions[0];
            e.build = first.build;
            e.windows = windowsName(first.build) + L" " + first.arch;
            e.version = versionOf(first);
            if (e.version.empty()) e.version = L"Build " + std::to_wstring(first.build);
        }
        else {
            e.group = image.state == ReadState::Waiting ? 1 : 2;
            e.windows = e.group == 1 ? L"Not read yet" : L"Cannot be used";
        }
        if (!wanted.empty()) {
            auto all = image.path + L"\n" + e.windows + L"\n" + e.version;
            for (auto& x : image.file.editions) all += L"\n" + x.name;
            if (lower(all).find(wanted) == all.npos) continue;
        }
        entries.push_back(std::move(e));
    }
    std::ranges::sort(entries, {}, [&](const Entry& e) { return std::tuple(e.group, ~e.build, e.windows, lower(e.folder), e.single, lower(home.images[e.image].path)); });

    std::vector<HomeRow> rows;
    const Entry* last = nullptr;
    for (auto& e : entries) {
        auto& image = home.images[e.image];
        const bool newWindows = !last || last->windows != e.windows, newVersion = newWindows || last->version != e.version;
        const bool newFolder = newVersion || last->single != e.single || !same(last->folder, e.folder);
        last = &e;
        const auto group = e.windows + L"|" + e.version;
        if (newWindows) rows.push_back({RowKind::Windows, 0, L"w|" + e.windows, L"", e.windows});
        if (newVersion && !e.version.empty()) rows.push_back({RowKind::Version, 1, L"v|" + group, L"", e.version});
        int level = e.version.empty() ? 1 : 2;
        const bool open = e.single || std::ranges::none_of(home.closed, [&](auto& c) { return same(c, e.folder); });
        if (newFolder) {
            auto name = fileOf(e.folder);
            HomeRow r{e.single ? RowKind::Place : RowKind::Folder, level, (e.single ? L"p|" : L"d|") + group + L"|" + lower(e.folder), L"", e.single && !name.empty() ? name : e.folder, e.single && !name.empty() ? e.folder : L""};
            r.folder = e.folder;
            r.open = open;
            rows.push_back(std::move(r));
        }
        if (!open) continue;

        HomeRow file{RowKind::File, ++level, L"f|" + image.path, L"", fileOf(image.path)};
        file.image = e.image;
        file.folder = folderOf(image.path);
        if (!e.single && file.folder.size() > e.folder.size() && same(file.folder.substr(0, e.folder.size()), e.folder)) file.before = joinPath(file.folder.substr(e.folder.size() + (e.folder.back() != L'\\')), L"");
        file.bad = e.group == 2;
        switch (image.state) {
        case ReadState::Waiting: file.status = L"Reading..."; break;
        case ReadState::Gone: file.status = L"Not found"; break;
        case ReadState::Foreign: file.status = L"No Windows in it"; break;
        case ReadState::Failed: file.status = image.why.empty() ? L"Cannot be read" : image.why; break;
        case ReadState::Ready:
            file.build = buildOf(image.file.editions.at(0));
            file.size = mbText(image.file.size);
            file.date = whenText(image.file.written, now);
            file.open = image.open;
        }
        rows.push_back(file);
        if (!file.open) continue;
        HomeRow inside{RowKind::Inside, ++level, L"i|" + image.path, L"", image.file.inside};
        inside.image = e.image;
        inside.folder = file.folder;
        inside.status = L"read-only";
        rows.push_back(std::move(inside));
        level++;
        for (size_t n = 0; n < image.file.editions.size(); n++) {
            auto& x = image.file.editions[n];
            HomeRow r{RowKind::Edition, level, L"e|" + image.path + L"|" + std::to_wstring(x.index), L"", std::to_wstring(x.index) + L". " + x.name, L"", buildOf(x)};
            r.image = e.image;
            r.edition = n;
            r.folder = file.folder;
            r.loaded = r.key == home.loaded;
            r.status = r.loaded ? L"Loaded" : whyNotLoadable(x);
            rows.push_back(std::move(r));
        }
    }
    return rows;
}

Actions actionsOf(const Home& home, const HomeRow* row) {
    Actions a;
    if (!row || row->kind == RowKind::Windows || row->kind == RowKind::Version) return a;
    a.where = true;
    if (row->kind == RowKind::Place) return a;
    a.forget = true;
    if (row->image >= home.images.size()) return a;
    auto& image = home.images[row->image];
    if (row->kind == RowKind::File) a.rename = a.remove = image.state != ReadState::Waiting && image.state != ReadState::Gone && !isSplit(image);
    if (row->kind == RowKind::Edition && row->edition < image.file.editions.size()) {
        a.whyNotLoad = whyNotLoadable(image.file.editions[row->edition]);
        a.load = a.whyNotLoad.empty();
    }
    return a;
}

std::vector<size_t> imagesOf(const Home& home, const HomeRow& row) {
    if (row.image != kNone) return {row.image};
    std::vector<size_t> all;
    if (row.kind == RowKind::Folder) for (size_t i = 0; i < home.images.size(); i++) if (same(home.images[i].dir, row.folder)) all.push_back(i);
    return all;
}

std::vector<std::wstring> addImages(Home& home, const std::wstring& dir, const std::vector<std::wstring>& files) {
    std::vector<std::wstring> added;
    for (auto& f : files) {
        auto there = std::ranges::find_if(home.images, [&](auto& i) { return same(i.path, f); });
        if (there != home.images.end()) {
            if (!dir.empty()) there->dir = dir;
            if (there->state != ReadState::Ready && there->state != ReadState::Waiting) added.push_back(f);     // the file can be there again, or whole now
            continue;
        }
        ImageRow row{f, dir};
        row.fresh = true;
        row.open = dir.empty();                           // one file was meant; a folder can hold many
        home.images.push_back(std::move(row));
        added.push_back(f);
    }
    return added;
}

std::string imagesText(const std::vector<ImageRow>& images) {
    std::string text;
    for (auto& i : images) text += utf8(i.dir + L"\t" + i.path + L"\n");
    return text;
}

std::vector<ImageRow> imagesFrom(std::string_view bytes) {
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
    Home home;
    for (size_t at = 0; at < bytes.size();) {
        auto end = std::min(bytes.find('\n', at), bytes.size());
        auto line = wide(bytes.substr(at, end - at));
        at = end + 1;
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        auto tab = line.find(L'\t');
        if (tab == line.npos || tab + 1 == line.size()) continue;
        addImages(home, line.substr(0, tab), {line.substr(tab + 1)});
    }
    for (auto& i : home.images) i.fresh = i.open = false;
    return std::move(home.images);
}

std::wstring renamed(const std::wstring& path, std::wstring name) {
    name = trimmed(name);
    auto old = fileOf(path), extension = old.substr(std::min(old.rfind(L'.'), old.size()));
    if (name.size() <= extension.size() || !same(name.substr(name.size() - extension.size()), extension)) name += extension;
    return joinPath(folderOf(path), name);
}

std::wstring renameProblem(const ImageRow& image, const std::wstring& name) { return trimmed(name).empty() ? L"Type a name." : nameProblem(fileOf(renamed(image.path, name)) == name ? name : trimmed(name)); }

std::wstring tempStatus(const TempFolder& t, int keepDays, int days, const SYSTEMTIME& now) {
    if (!t.staged) return L"Not complete";
    if (keepDays && days >= keepDays) return std::to_wstring(days) + L" days old, deleted before the next build";
    std::wstring text = t.wimMade ? L"WIM made" : L"Staged";
    if (!keepDays) return text;
    FILETIME f;
    SYSTEMTIME until{};
    SystemTimeToFileTime(&now, &f);
    auto at = ((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) + (uint64_t)(keepDays - days) * 864'000'000'000;
    f = {(DWORD)at, (DWORD)(at >> 32)};
    FileTimeToSystemTime(&f, &until);
    return text + L", kept until " + dayAndMonth(until.wDay, until.wMonth);
}

bool isUpdatesFolder(const std::wstring& name) {
    static const std::wregex form(L"\\d+\\.\\d+\\.(x64|x86|arm64)", std::regex::icase);
    return std::regex_match(name, form);
}
std::wstring buildOf(const Edition& e) { return std::to_wstring(e.build) + L"." + std::to_wstring(e.spBuild); }

LoadButton loadButton(bool loaded, bool staging, bool own, bool any) { return staging ? LoadButton::Cancel : !loaded || (any && !own) ? LoadButton::Load : LoadButton::Unload; }

std::optional<LoadQuestion> loadQuestion(const StagePlan& plan, const Edition& next, const Edition* loaded, const std::wstring& place, bool whole) {
    auto named = [](const Edition& e) { return e.name + L" " + versionOf(e) + L" (" + buildOf(e) + L")"; };
    const bool other = loaded && !same(place, plan.place);
    if (plan.reuse && !other) return {};
    LoadQuestion q;
    q.choose = other, q.keep = whole;
    q.main = other ? named(*loaded) + L" is loaded. Keep its temporary WinSxS folder?" : L"Make the temporary WinSxS folder for " + named(next) + L"?";
    if (other && !whole) q.more = L"That folder is not complete: an update went in only halfway, so it must be made again before it can be used. WIMs that were made stay in both cases.\n\n";
    else if (other) q.more = L"If you keep it, it stays as it is, with its updates, and Load brings it back at once. If you delete it, it must be made again. WIMs that were made stay in both cases.\n\n";
    q.more += plan.reuse ? named(next) + L" has a folder already. It is used as it is." : (other ? named(next) + L" gets a folder of its own. " : L"") + L"The WinSxS of this edition is copied from the image, " + sizeText(plan.bytes) + L". That takes some minutes. After that you can add updates and make the WIM.";
    if (plan.reuse) return q;                             // what follows was said when its folder was made
    if (withoutUpdates(next)) q.warn = true, q.more += L"\n\nThis image has no updates in it. A WIM that is made without adding any repairs only PCs of the first build, " + buildOf(next) + L".";
    if (fewOriginals(plan.originals)) q.warn = true, q.more += L"\n\nThis image is not a good start: " + std::to_wstring(plan.originals.lost) + L" of " + std::to_wstring(plan.originals.updated) + L" updated parts have lost their original files, and updates build on those. Many parts of the updates can be left out. Better is an ISO as Microsoft has it, or a WIM that was not cleaned with ResetBase.";
    return q;
}

// ---------------------------------------------------------------- Updates


std::wstring lineOf(const UpdateInfo& u) {
    auto name = u.kb.empty() ? fileOf(u.file) : u.kb;
    return u.title.empty() ? name : name + L" - " + u.title;
}

bool sameUpdate(const UpdateInfo& a, const UpdateInfo& b) { return same(a.file, b.file) || (!a.package.empty() && same(a.package, b.package) && a.version == b.version && (a.kb.empty() || b.kb.empty() || same(a.kb, b.kb))); }

Sorted addUpdates(std::vector<UpdateRow>& list, Peeked found, const ImageDetails* details, uint32_t family) {
    Sorted s;
    s.bad = std::move(found.bad);
    const auto before = list.size();
    for (auto& row : found.good) {
        auto& u = row.info;
        auto twin = std::ranges::find_if(list, [&](auto& r) { return sameUpdate(r.info, u); });
        if (twin != list.end()) { if ((size_t)(twin - list.begin()) < before) s.bad.push_back({u.file, L"It is on the list already."}); }
        else if (!u.needed) s.bad.push_back({u.file, L"It holds only recovery or setup files, nothing for a repair source."});
        else if (details && hasUpdate(*details, u, family)) s.have.push_back(u);
        else list.push_back(row), s.added++;
    }
    std::ranges::stable_sort(list, {}, [](auto& r) { return loadKey(r.info, r.order); });
    return s;
}

std::vector<UpdateInfo> updatesInFolder(std::vector<UpdateRow>& list, const KnownList* before, const std::vector<UpdateRow>& found, std::vector<UpdateInfo>& gone, const ImageDetails* details, uint32_t family) {
    std::vector<UpdateInfo> in;
    auto listed = [&](const UpdateInfo& u) { return std::ranges::any_of(list, [&](auto& r) { return sameUpdate(r.info, u); }); };
    for (auto& u : found) {
        const bool known = before && std::ranges::any_of(before->in, [&](auto& b) { return sameUpdate(b, u.info); });
        if (!known && !listed(u.info)) addUpdates(list, {{u}, {}}, details, family);
        if (listed(u.info) || (known && !(details && hasUpdate(*details, u.info, family)))) in.push_back(u.info);
    }
    std::erase_if(gone, [&](auto& g) {
        const UpdateInfo* was = nullptr;                  // only its file is known now
        if (before) for (auto& b : before->in) if (same(b.file, g.file)) was = &b;
        for (auto& r : list) if (!was && same(r.info.file, g.file)) was = &r.info;
        if (was) in.push_back(*was);
        return was != nullptr;
    });
    return in;
}

std::vector<UpdateInfo> takeOutInstalled(std::vector<UpdateRow>& list, const ImageDetails& details, uint32_t family) {
    std::vector<UpdateInfo> out;
    std::erase_if(list, [&](auto& r) {
        if (!hasUpdate(details, r.info, family)) return false;
        out.push_back(r.info);
        return true;
    });
    return out;
}

std::vector<Message> messagesOf(const Sorted& s) {
    std::vector<Message> all;
    if (!s.have.empty()) {
        Message m{L"Already installed", s.have.size() == 1 ? L"This image already has this update. It was not added." : L"This image already has these updates. They were not added.", {}, false};
        for (auto& u : s.have) m.lines.push_back(lineOf(u) + (u.version.empty() ? L"" : L" (" + shortVersion(u.version) + L")"));
        all.push_back(std::move(m));
    }
    if (!s.bad.empty()) {
        Message m{L"Not added", s.bad.size() == 1 ? L"This file was not added." : L"These files were not added."};
        for (auto& b : s.bad) m.lines.push_back(fileOf(b.file) + L": " + b.why);
        all.push_back(std::move(m));
    }
    return all;
}

std::wstring checkpointHint(const std::vector<UpdateRow>& list, const Edition& edition, bool inFolder) {
    const auto level = checkpointOfFamily(familyOf(edition.build));
    if (!level || edition.spBuild == level || inFolder || std::ranges::any_of(list, [](auto& r) { return r.info.kb == kCheckpointKb; })) return L"";
    if (std::ranges::none_of(list, [&](auto& r) { return r.info.ubr > level; })) return L"";
    return std::wstring(kCheckpointKb) + L" is not on the list. The Windows updates here build on it, and without it many of their parts can be left out. Add its file, or get it with Download.";
}

std::vector<PackRow> packRows(const ImageDetails* d, const std::set<std::wstring>& closed) {
    if (!d) return {{L"", L"Reading..."}};
    if (!d->readable) return {{L"", L"This image does not say what is installed"}};
    std::vector<PackRow> rows;
    auto group = [&](const wchar_t* key, const wchar_t* name) {
        rows.push_back({key, name, L"", L"", 0, !closed.contains(key)});
        return rows.back().open;
    };
    auto add = [&](const std::vector<Installed>& list) {
        for (auto& i : list) rows.push_back({L"", i.kb.empty() ? i.title.empty() ? i.name : i.title : i.title.empty() ? i.kb : i.kb + L" - " + i.title, shortVersion(i.version), textOf(i.state), 1});
    };
    if (group(L"updates", L"Updates")) add(d->updates);
    if (group(L"languages", L"Languages")) add(d->languages);
    if (group(L"features", L"Features")) for (auto& f : d->features) rows.push_back({L"", f.name, L"", f.state, 1});
    return rows;
}

// ---------------------------------------------------------------- Download

std::vector<FoundRow> foundRows(const std::vector<CatalogEntry>& entries, const Edition& edition, const ImageDetails* details, const std::vector<UpdateRow>& list, const std::vector<OnDisk>& files, int months) {
    // An image tells no date of its .NET updates. Microsoft gives newer ones higher numbers
    auto numberOf = [](const std::wstring& kb) { return _wtoi(kb.c_str() + std::min(kb.find_first_of(L"0123456789"), kb.size())); };
    int net = 0;
    if (details) for (auto& i : details->updates) if (i.state == PackageState::Installed && i.name.starts_with(L"Package_for_DotNetRollup")) net = std::max(net, numberOf(i.kb));
    const auto family = familyOf(edition.build);
    const auto versions = catalogVersionsOf(edition);
    auto names = [](const CatalogEntry& e, const std::wstring& v) { return std::ranges::count(e.versions, v) > 0; };
    auto buildOfVersion = [&](const std::wstring& v) { for (auto b = family; b < family + 1000; b++) if (displayVersion(b) == v) return b; return edition.build; };
    // Only the newest updates of 24H2 and later have a build number in their title. For the others, what the image has tells how old it is
    std::string since;
    if (details) for (auto& e : entries) if (!e.dotnet && std::ranges::any_of(details->updates, [&](auto& i) { return i.kb == e.kb && i.state == PackageState::Installed; })) since = std::max(since, e.date);
    // Windows 10 can have .NET 4.8 or 4.8.1, with an update for each and one for both
    static const std::wregex framework(L"\\.NET Framework ([0-9., and]+) for Windows");
    auto netOf = [](const CatalogEntry& e) { std::wsmatch m; return e.dotnet && std::regex_search(e.title, m, framework) ? m[1].str() : L""; };
    const bool ten = family == 19041;
    // Titles from before 2025-07-22 have no build number. An update is older than each one that came later
    auto below = [&](const CatalogEntry& e) {
        uint32_t next = UINT32_MAX;
        for (auto& o : entries) if (!o.dotnet && o.ubr && o.date > e.date) next = std::min(next, o.ubr);
        return next;
    };
    std::vector<FoundRow> rows;
    static const std::wregex named(L",?( [Vv]ersion)? (\\d\\dH\\d|2004)\\b");    // an update has a title for each version, and this is the first of them. A row for other versions says so itself
    for (auto e : entries) {
        if (e.kb == kCheckpointKb) e.ubr = checkpointOfFamily(family);
        const bool other = !e.versions.empty() && std::ranges::none_of(versions, [&](auto& v) { return names(e, v); });
        FoundRow r{e, std::regex_replace(titleOf({e}), named, L""), e.ubr ? std::to_wstring(other ? buildOfVersion(e.versions[0]) : edition.build) + L"." + std::to_wstring(e.ubr) : L""};
        if (other) r.other = L"for " + versionsText(e.versions, L"and") + L" PCs";
        r.installed = (e.ubr && e.ubr == edition.spBuild) || (details && std::ranges::any_of(details->updates, [&](auto& i) { return i.kb == e.kb && i.state == PackageState::Installed; }));
        r.older = !r.installed && (e.dotnet ? !other && numberOf(e.kb) < net : e.ubr ? e.ubr < edition.spBuild : !e.date.empty() && (below(e) <= edition.spBuild || e.date < since));
        if (ten && e.dotnet) r.title = std::regex_replace(r.title, std::wregex(L"\\.NET.*"), L".NET " + netOf(e));
        r.listed = std::ranges::any_of(list, [&](auto& u) { return u.info.kb == e.kb; });
        std::map<std::wstring, const OnDisk*> parts;      // by name: one can be in both folders
        size_t made = 0;
        for (auto& f : files) for (auto& o : f.of) if (o.kb == e.kb && o.files > 1) {
            auto& at = parts[lower(fileOf(f.path))];
            if (!at || (f.verified && !at->verified)) at = &f;
            made = o.files;
        }
        const bool all = made && parts.size() >= made;
        if (all) for (auto& [name, f] : parts) {
            if (r.path.empty()) r.path = f->path, r.file = FileState::Verified;
            else r.more.push_back(f->path);
            if (!f->verified) r.file = FileState::Unverified;
        }
        bool known = false;                               // that r.path belongs to it
        if (!all) for (auto& f : files) {
            const auto of = std::ranges::find(f.of, e.kb, &PartOf::kb);
            if (of != f.of.end() && of->files > 1) continue;                    // a part is not the whole
            const auto name = lower(fileOf(f.path));
            if (name.find(lower(e.kb) + L"-") == name.npos || name.find(L"arm64") != name.npos || name.find(L"-x86") != name.npos) continue;
            if (!f.verified && !name.ends_with(L".msu") && !isCatalogName(name)) continue;           // a .cab of the user: the checksum of the catalog is of another file
            const auto state = f.verified && !made ? FileState::Verified : FileState::Unverified;                // with parts of it here the catalog has to say whether this one is all
            if (const bool its = of != f.of.end(); std::pair(state, its) > std::pair(r.file, known)) r.file = state, r.path = f.path, known = its;
        }
        rows.push_back(std::move(r));
    }
    std::set<std::pair<bool, std::wstring>> kinds;
    for (auto& r : rows) kinds.insert({r.entry.dotnet, netOf(r.entry)});
    for (auto& kind : kinds) {
        // By the month first: not all titles have a build number, and the date can be that of a later correction. What cannot be compared is not older
        auto before = [&](const FoundRow& a, const FoundRow& b) {
            const auto one = monthOf(a.entry), other = monthOf(b.entry);
            if (one != other && !(one.empty() && other.empty())) return !one.empty() && !other.empty() && one < other;
            if (a.entry.ubr && b.entry.ubr) return a.entry.ubr < b.entry.ubr;
            return !a.entry.date.empty() && !b.entry.date.empty() && a.entry.date < b.entry.date;
        };
        auto isOne = [&](const FoundRow& r) { return r.entry.dotnet == kind.first && netOf(r.entry) == kind.second; };
        // One for several versions is replaced when each of them has a newer one. All versions of Windows 10 have the same updates
        auto isFor = [&](const FoundRow& r, const std::wstring& v) { return ten || r.entry.versions.empty() || names(r.entry, v); };
        std::map<std::wstring, const FoundRow*> newest;
        for (auto& v : versionsOfFamily(family)) for (auto& r : rows) if (isOne(r) && isFor(r, v) && !r.entry.preview) if (auto& n = newest[v]; !n || before(*n, r)) n = &r;
        for (auto& r : rows) if (isOne(r)) {
            std::wstring by;
            bool all = true;
            for (auto& v : versionsOfFamily(family)) if (isFor(r, v)) {
                const auto n = newest[v];
                if (!n || !before(r, *n)) all = false;
                else if (by.empty() || std::ranges::count(versions, v)) by = n->entry.kb;
            }
            if (all && !isKnownCheckpoint(r.entry.kb)) r.coveredBy = by;
        }
    }
    tickDefault(rows, months);
    return rows;
}

void tickDefault(std::vector<FoundRow>& rows, int months) {
    for (auto& r : rows) r.ticked = false;
    for (auto i : shownRows(rows, months, Show::NotInstalled, L"")) rows[i].ticked = rows[i].can() && rows[i].other.empty() && !(rows[i].entry.dotnet && rows[i].entry.title.find(L"Windows 10") != std::wstring::npos && rows[i].entry.title.find(L"4.8.1") != std::wstring::npos);
}

namespace {

// Whether a row is of the last months, counted from the newest for the version of the image: another version can get updates when its own have ended. From the newest of all if it has none
std::function<bool(const FoundRow&)> within(const std::vector<FoundRow>& rows, int months) {
    auto monthOf = [](const FoundRow& r) { return r.entry.date.size() < 7 ? 0 : std::atoi(r.entry.date.c_str()) * 12 + std::atoi(r.entry.date.c_str() + 5); };
    int newest = 0;
    for (auto& r : rows) if (r.other.empty()) newest = std::max(newest, monthOf(r));
    if (!newest) for (auto& r : rows) newest = std::max(newest, monthOf(r));
    return [=](const FoundRow& r) { return !months || !monthOf(r) || monthOf(r) > newest - months; };          // 0: the catalog gave no date
}

}

std::vector<size_t> shownRows(const std::vector<FoundRow>& rows, int months, Show show, std::wstring text) {
    const auto now = within(rows, months);
    text = lower(trimmed(text));
    // The same update is 26100.9711, 26200.9711 and 26300.9711: only the version of the image is in the list
    auto hasBuild = [build = text.starts_with(L"10.0.") ? text.substr(5) : text](const FoundRow& r) {
        const auto dot = build.find(L'.');
        const bool family = dot != build.npos && dot && !r.version.empty() && familyOf(_wtoi(build.c_str())) == familyOf(_wtoi(r.version.c_str()));
        return r.version.find(family ? r.version.substr(0, r.version.find(L'.')) + build.substr(dot) : build) != r.version.npos;
    };
    std::vector<size_t> shown;
    for (size_t i = 0; i < rows.size(); i++) {
        auto& r = rows[i];
        const bool kind = show == Show::All || (show == Show::Downloaded ? r.file != FileState::None : !r.installed);
        if (text.empty() ? now(r) && kind : lower(r.entry.kb + L" " + r.title).find(text) != text.npos || hasBuild(r)) shown.push_back(i);
    }
    return shown;
}

std::wstring checkedText(const std::vector<FoundRow>& rows, const std::vector<size_t>& shown) {
    size_t ticked = 0, away = 0, get = 0, check = 0, ready = 0;
    uint64_t bytes = 0;
    for (size_t i = 0; i < rows.size(); i++) if (auto& r = rows[i]; r.ticked) {
        ticked++;
        if (!std::ranges::count(shown, i)) away++;
        if (r.file == FileState::Verified) ready++;
        else if (r.file == FileState::Unverified) check++;
        else get++, bytes += r.entry.size;
    }
    if (!ticked) return L"Nothing is checked.";
    auto part = [](const wchar_t* name, size_t n) { return n ? name + std::to_wstring(n) : L""; };
    return L"Checked: " + std::to_wstring(ticked) + (away ? L" (" + std::to_wstring(away) + L" not shown)" : L"") + part(L". To download: ", get) + (bytes ? L" (" + sizeText(bytes) + L")" : L"") + part(L". To verify: ", check) + part(L". Ready to add: ", ready) + L".";
}

namespace {

std::wstring monthsText(const std::vector<CatalogMonth>& all, uint32_t family) {               // "2026-08, 2026-11 to 2027-01", or "24H2 2026-08, 25H2 2026-08"
    if (family != 19041 && versionsOfFamily(family).size() > 1) {              // of Windows 10 a month is that of all versions
        std::wstring text;
        for (auto& v : versionsOfFamily(family)) {
            std::vector<CatalogMonth> its;
            for (auto& m : all) if (m.version == v) its.push_back(m);
            if (!its.empty()) text += (text.empty() ? L"" : L", ") + v + L" " + monthsText(its, 0);
        }
        return text;
    }
    auto months = all;
    std::ranges::sort(months, {}, &CatalogMonth::month);
    auto count = [](const CatalogMonth& m) { return std::stoi(m.month) * 12 + std::stoi(m.month.substr(5)); };
    std::wstring text;
    for (size_t i = 0, last; i < months.size(); i = last + 1) {
        for (last = i; last + 1 < months.size() && count(months[last + 1]) == count(months[last]) + 1;) last++;
        text += (i ? L", " : L"") + wide(months[i].month) + (last > i ? L" to " + wide(months[last].month) : L"");
    }
    return text;
}

}

std::wstring versionsText(const std::vector<std::wstring>& versions, const wchar_t* last) {
    std::wstring text;
    for (size_t i = 0; i < versions.size(); i++) text += (!i ? L"" : i + 1 < versions.size() ? L", " : L" " + std::wstring(last) + L" ") + versions[i];
    return text;
}

std::wstring emptyText(const std::vector<CatalogMonth>& all, uint32_t family) {
    const auto& versions = versionsOfFamily(family);
    std::wstring nothing;
    std::vector<CatalogMonth> late;
    for (auto& m : all) if (std::ranges::count(versions, m.version) && !m.gone) {
        if (m.month.empty()) nothing += (nothing.empty() ? L"" : L", ") + m.version;
        else late.push_back(m);
    }
    if (!late.empty()) nothing += (nothing.empty() ? L"" : L", ") + monthsText(late, family);
    return nothing.empty() ? L"" : L"The catalog gave nothing for " + nothing + L". Refresh asks again.";
}

std::wstring goneText(const std::vector<CatalogMonth>& all, uint32_t family) {
    const auto& versions = versionsOfFamily(family);
    std::vector<CatalogMonth> gone;
    for (auto& m : all) if (std::ranges::count(versions, m.version) && m.gone) gone.push_back(m);
    return gone.empty() ? L"" : L"Microsoft no longer offers the updates of " + monthsText(gone, family) + L".";
}

std::wstring clockText(const std::string& today, const std::vector<CatalogEntry>& entries, uint32_t family) {
    std::string newest;
    for (auto& e : entries) newest = std::max(newest, e.date);
    if (newest.empty()) for (auto& v : versionsOfFamily(family)) if (const auto first = firstMonthOf(family, v); newest.empty() || first < newest) newest = first;
    return today >= newest ? L"" : L"The date of this PC, " + wide(today) + L", seems to be wrong: the catalog has updates from " + wide(newest) + L".";
}

std::wstring newWindowsText(const std::vector<std::wstring>& names) {
    std::wstring all;
    for (auto& n : names) all += (all.empty() ? L"" : L", ") + n;
    return all.empty() ? L"" : L"The catalog also has updates for " + all + L". This version of the program does not know that Windows yet.";
}

std::wstring binText(size_t moved, size_t gone, const std::vector<std::wstring>& stay, bool stopped, const std::wstring& error) {
    auto count = [](size_t n) { return std::to_wstring(n) + (n == 1 ? L" file" : L" files"); };
    auto were = [&](size_t n) { return count(n) + (n == 1 ? L" was" : L" were"); };
    auto text = moved || (!gone && stay.empty()) ? were(moved) + L" moved to the Recycle Bin. " : L"";
    if (gone) text += were(gone) + L" deleted for good, because the Recycle Bin has no room for that much. ";
    if (!stay.empty()) text += count(stay.size()) + (stay.size() == 1 ? L" did not go to the Recycle Bin and stays: " : L" did not go to the Recycle Bin and stay, the first is ") + fileOf(stay[0]) + (error.empty() ? L"" : L". ");
    if (text.ends_with(L' ') && error.empty()) text.pop_back();
    return stopped ? L"Stopped. " + text : text + error;
}

std::vector<size_t> supersededRows(const std::vector<FoundRow>& rows, int months, Show show, const std::wstring& text) {
    auto old = shownRows(rows, 0, show, text);
    std::erase_if(old, [&, now = within(rows, months)](size_t i) { return rows[i].coveredBy.empty() || rows[i].listed || now(rows[i]); });
    return old;
}

std::vector<std::wstring> supersededFiles(const std::vector<FoundRow>& rows, const std::vector<size_t>& of) {
    std::vector<std::wstring> files;
    auto filesOf = [](const FoundRow& r) { auto all = r.more; if (!r.path.empty()) all.insert(all.begin(), r.path); return all; };
    std::vector<std::wstring> needed;                     // two updates can have a file in common
    for (size_t i = 0; i < rows.size(); i++) if (!std::ranges::count(of, i)) std::ranges::move(filesOf(rows[i]), std::back_inserter(needed));
    for (auto i : of) for (auto& f : filesOf(rows[i])) if (!std::ranges::count(needed, f) && !std::ranges::count(files, f)) files.push_back(f);
    return files;
}

std::vector<std::wstring> listedFiles(const std::vector<UpdateRow>& now, const std::map<std::wstring, KnownList>& others, const std::wstring& but) {
    std::vector<std::wstring> files;
    for (auto& u : now) files.push_back(u.info.file);
    for (auto& [store, known] : others) if (store != but) for (auto& u : known.list) files.push_back(u.info.file);
    return files;
}

bool isKnownCheckpoint(const std::wstring& kbOrFile) {
    if (kbOrFile.empty()) return false;
    if (same(kbOrFile, kCheckpointKb) || isCheckpoint(kbOrFile)) return true;
    const auto low = lower(kbOrFile), base = lower(fileOf(kbOrFile));
    try {
        const auto text = loadList(L"checkpoints.txt");
        for (size_t at = 0; at < text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            auto line = lower(trimmed(wide(std::string_view(text).substr(at, end - at))));
            at = end + 1;
            if (line.empty()) continue;
            if (low == line || base == line || (line.starts_with(L"kb") && base.find(line) != base.npos)) return true;
        }
    }
    catch (const Error&) {}
    return false;
}

std::wstring whyNotDeleted(const UpdateInfo& u, const std::vector<std::wstring>& elsewhere, const std::vector<std::wstring>& made) {
    auto in = [&](const std::vector<std::wstring>& files) { return std::ranges::any_of(files, [&](auto& f) { return same(f, u.file); }); };
    if (isKnownCheckpoint(u.kb) || isKnownCheckpoint(u.file)) return L"Newer updates build on " + (u.kb.empty() ? std::wstring(kCheckpointKb) : u.kb) + L".";
    if (in(elsewhere)) return L"It is on the list of another image, too. Take it off there first.";
    if (in(made)) return L"It is in a temporary WinSxS folder. If that folder has to be made again, the file is needed. Delete the folder on Home first.";
    return L"";
}

std::vector<std::wstring> notListed(std::vector<std::wstring> files, const std::vector<UpdateRow>& list) {
    std::erase_if(files, [&](auto& f) { return std::ranges::any_of(list, [&](auto& u) { return same(u.info.file, f) || (isCatalogName(f) && same(fileOf(u.info.file), fileOf(f))) || (u.info.kb == kCheckpointKb && isCheckpoint(f)) || (!u.info.kb.empty() && isKnownCheckpoint(u.info.kb) && lower(fileOf(f)).find(lower(u.info.kb)) != f.npos); }); });
    return files;
}

// ---------------------------------------------------------------- Apply

std::vector<Step> stepsOf(const BuildOrder& o, uint64_t staged) {
    std::vector<Step> steps{{StepKind::Stage, 0, L"Stage WinSxS of " + o.edition.name + (o.temp.empty() ? L"" : L" (done with Load)"), gbExact(staged)}};
    for (size_t i = 0; i < o.old.size(); i++) steps.push_back({StepKind::Drop, i, L"Delete " + o.old[i].name + L" (" + std::to_wstring(daysOld(o.old[i])) + L" days old)", mbText(o.old[i].bytes) + L" MB"});
    for (size_t i = 0; i < o.updates.size(); i++) steps.push_back({StepKind::Add, i, L"Add " + lineOf(o.updates[i]), mbText(o.updates[i].size) + L" MB"});
    steps.push_back({StepKind::Check, 0, L"Check the WinSxS folder"});
    steps.push_back({StepKind::Build, 0, L"Build " + fileOf(o.wim)});
    steps.push_back({StepKind::Verify, 0, L"Check the WIM"});
    return steps;
}

bool startsFresh(const std::vector<UpdateInfo>& in, const std::vector<UpdateRow>& list) {
    auto has = [](auto& all, auto& u, auto info) { return std::ranges::any_of(all, [&](auto& a) { return sameUpdate(info(a), u); }); };
    if (std::ranges::any_of(in, [&](auto& i) { return !has(list, i, [](auto& r) { return r.info; }); })) return true;
    // .NET 3.5 has to go in before the monthly updates, which are not loaded a second time for it
    return !in.empty() && std::ranges::any_of(list, [&](auto& u) { return loadKey(u.info, INT_MAX).kind == 0 && !has(in, u.info, [](auto& i) { return i; }); });
}

std::vector<Need> spaceFor(const BuildOrder& o, uint64_t staged) {
    uint64_t store = staged ? staged : 14ull << 30, grows = 0, more = 0, unpack = 0;             // measured: Pro and Enterprise have 13 GB
    const bool there = !o.temp.empty() || !o.fresh.empty();                    // a folder that is made anew goes first, and its room is free then
    for (auto& u : o.updates) {
        const bool in = there && std::ranges::any_of(o.in, [&](auto& f) { return same(f, u.file); });        // then it is in the size of the folder
        if (!in) more += u.size * 2;                      // as the loader asks for: needsOf()
        if (!in || o.temp.empty()) grows += u.size * 2, unpack = std::max(unpack, u.unpack);
    }
    std::vector<Need> needs{{o.work, (there ? 0 : store) + grows}};
    std::vector<Need> later{{folderOf(o.wim), wimSpaceFor(store + more)}};
    if (unpack && same(diskOf(later[0].dir), diskOf(o.unpack))) later[0].bytes = std::max(later[0].bytes, unpack);       // what was unpacked is gone before the WIM is written
    else if (unpack) later.push_back({o.unpack, unpack});
    for (auto& n : later) if (same(diskOf(n.dir), diskOf(o.work))) needs[0].bytes += n.bytes;
        else needs.push_back(n);
    return needs;
}

std::vector<std::wstring> notesOf(const BuildOrder& o, const std::vector<Need>& needs, const std::function<std::optional<uint64_t>(const std::wstring&)>& free) {
    std::vector<std::wstring> notes;
    for (auto& n : needs) {
        auto f = free(n.dir);
        notes.push_back(L"Needs about " + sizeText(n.bytes) + L" free on " + diskOf(n.dir) + L" while it works." + (!f ? L"" : *f < n.bytes ? L" Only " + sizeText(*f) + L" are free." : L" " + sizeText(*f) + L" are free."));
    }
    if (!o.updates.empty()) notes.push_back(L"If this image was made with older versions removed, some parts of the updates can be left out. The result says which.");
    const bool shared = std::ranges::count(std::initializer_list<std::wstring>{L"Professional", L"Enterprise", L"Education"}, o.edition.id);       // measured: the same WinSxS in one image file
    notes.push_back(shared ? L"This WIM is for Pro, Enterprise and Education, which have the same files. Home and the N editions need one of their own." : L"This WIM is for " + o.edition.name + L". Other editions need one of their own.");
    return notes;
}

int percentOf(size_t step, size_t steps, double part) { return steps ? (int)std::clamp((step + std::clamp(part, 0.0, 1.0)) * 100 / steps, 0.0, 100.0) : 0; }
uint64_t spaceToStage(uint64_t store, uint64_t old) { return store - std::min(old, store) + wimSpaceFor(store); }

std::wstring overall(size_t step, size_t steps, double part) { return std::to_wstring(percentOf(step, steps, part)) + L" %"; }

Question stopQuestion(Busy what, bool closing) {
    const std::wstring end = closing ? L" and close the program?" : L"?";
    switch (what) {
    case Busy::Stage: return {L"Stop staging" + end, L"What was made of the temporary WinSxS folder so far is deleted. The next time, Load begins again."};
    case Busy::Build: return {L"Stop making the WIM" + end, L"No new WIM is made then. A file of that name from before stays as it is.\n\nThe temporary folder stays too. If you press Process again, updates that are in it already are skipped."};
    case Busy::Copy: return {L"Stop copying" + end, L"No half copy is left. A file of that name from before stays as it is."};
    case Busy::Download: return {L"Stop downloading" + end, L"Files that are complete stay in the downloads folder. A half one goes on from there the next time."};
    default: return {closing ? L"Close the program?" : L"Stop?", L"Nothing is lost."};
    }
}

// ---------------------------------------------------------------- Copy

std::wstring dismFor(const std::wstring& wim) { return L"DISM /Online /Cleanup-Image /RestoreHealth /Source:\"wim:" + wim + L":1\" /LimitAccess"; }

std::wstring dismCommandFor(RepairMode mode, const std::wstring& wim) {
    if (mode == RepairMode::WinPe)
        return L"DISM /Image:D:\\ /Cleanup-Image /RestoreHealth /Source:\"wim:" + wim + L":1\" /LimitAccess /ScratchDir:D:\\Temp\\DismScratch";
    if (mode == RepairMode::Mounted)
        return L"DISM /Image:C:\\Mount /Cleanup-Image /RestoreHealth /Source:\"wim:" + wim + L":1\" /LimitAccess";
    return dismFor(wim);
}

std::wstring dismHelpFor(RepairMode mode) {
    if (mode == RepairMode::WinPe)
        return L"Drive letters can be different in WinPE. Replace D: with the drive of the Windows to repair, and make the folder D:\\Temp\\DismScratch first. Then run: sfc /scannow /offbootdir=D:\\ /offwindir=D:\\Windows";
    if (mode == RepairMode::Mounted)
        return L"Replace C:\\Mount with the folder where your offline WIM is mounted.";
    return L"Run it as administrator on the PC, then run sfc /scannow.";
}

std::string winpeRepairScript() {
    return
        "# WinSxSForge WinPE offline repair helper\r\n"
        "# Start it in WinPE, which must have PowerShell, from the folder with the WIM:\r\n"
        "#   powershell -ExecutionPolicy Bypass -File Repair-OfflineWinPE.ps1\r\n"
        "param([string]$OsDrive, [string]$WimPath)\r\n"
        "$ErrorActionPreference = 'Stop'\r\n"
        "$here = Split-Path -Parent $MyInvocation.MyCommand.Path\r\n"
        "function Select-One([string]$What, [string[]]$Items) {\r\n"
        "    if ($Items.Count -eq 1) { return $Items[0] }\r\n"
        "    for ($i = 0; $i -lt $Items.Count; $i++) { Write-Host \"  $($i + 1)  $($Items[$i])\" }\r\n"
        "    do { $n = (Read-Host \"$What (1-$($Items.Count))\") -as [int] } until ($n -ge 1 -and $n -le $Items.Count)\r\n"
        "    return $Items[$n - 1]\r\n"
        "}\r\n"
        "if (-not $OsDrive) {\r\n"
        "    $found = @([System.IO.DriveInfo]::GetDrives() | Where-Object { $_.IsReady -and $_.Name -ne \"$env:SystemDrive\\\" } | ForEach-Object { $_.Name.TrimEnd('\\') } |\r\n"
        "        Where-Object { (Test-Path \"$_\\Windows\\System32\\config\\SOFTWARE\") -and (Test-Path \"$_\\Windows\\WinSxS\") })\r\n"
        "    if (-not $found) {\r\n"
        "        Write-Warning 'No offline Windows was found. If its drive is locked by BitLocker, unlock it first: manage-bde -unlock C: -RecoveryPassword <key>'\r\n"
        "        exit 1\r\n"
        "    }\r\n"
        "    $OsDrive = Select-One 'Which Windows is to be repaired?' $found\r\n"
        "}\r\n"
        "$OsDrive = $OsDrive.TrimEnd('\\')\r\n"
        "Write-Host \"Offline Windows found on $OsDrive\" -ForegroundColor Cyan\r\n"
        "# The build is only shown. A damaged registry does not stop the repair\r\n"
        "$hiveKey = 'HKLM\\ForgeOfflineSW'\r\n"
        "& reg.exe load $hiveKey \"$OsDrive\\Windows\\System32\\config\\SOFTWARE\" | Out-Null\r\n"
        "if ($LASTEXITCODE -eq 0) {\r\n"
        "    try {\r\n"
        "        $cv = Get-ItemProperty \"Registry::HKEY_LOCAL_MACHINE\\ForgeOfflineSW\\Microsoft\\Windows NT\\CurrentVersion\"\r\n"
        "        Write-Host \"Detected OS: $($cv.DisplayVersion) ($($cv.CurrentBuildNumber).$($cv.UBR))\" -ForegroundColor Green\r\n"
        "    } catch { Write-Warning \"The build cannot be read: $_\" }\r\n"
        "    finally { $cv = $null; [gc]::Collect(); [gc]::WaitForPendingFinalizers(); & reg.exe unload $hiveKey | Out-Null }\r\n"
        "}\r\n"
        "if (-not $WimPath) {\r\n"
        "    $wims = @(Get-ChildItem -Path $here -Filter '*.wim' -File | Sort-Object LastWriteTime -Descending)\r\n"
        "    if ($wims.Count -eq 0) { Write-Warning \"No .wim file found in $here\"; exit 1 }\r\n"
        "    $WimPath = Select-One 'Which WIM fits this Windows?' $wims.FullName\r\n"
        "}\r\n"
        "$scratch = \"$OsDrive\\Temp\\DismScratch\"\r\n"
        "New-Item -ItemType Directory -Path $scratch -Force | Out-Null\r\n"
        "$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'\r\n"
        "$dismLog = Join-Path $here \"WinPE_DISM_$stamp.log\"\r\n"
        "try { New-Item -ItemType File -Path $dismLog | Out-Null } catch { $dismLog = \"$OsDrive\\Temp\\WinPE_DISM_$stamp.log\" }   # a share can be read-only\r\n"
        "Write-Host \"Running offline DISM RestoreHealth from $WimPath ...\" -ForegroundColor Cyan\r\n"
        "& DISM.exe \"/Image:$OsDrive\\\" /Cleanup-Image /RestoreHealth \"/Source:wim:$($WimPath):1\" /LimitAccess \"/ScratchDir:$scratch\" \"/LogPath:$dismLog\"\r\n"
        "$rc = $LASTEXITCODE\r\n"
        "Remove-Item -Path $scratch -Recurse -Force -ErrorAction SilentlyContinue\r\n"
        "if ($rc -ne 0 -and $rc -ne 3010) { Write-Warning \"Offline DISM failed (exit $rc). Log: $dismLog\"; exit $rc }\r\n"
        "Write-Host 'Offline DISM succeeded. Running offline SFC...' -ForegroundColor Green\r\n"
        "& sfc.exe /scannow \"/offbootdir=$OsDrive\\\" \"/offwindir=$OsDrive\\Windows\"\r\n"
        "exit $LASTEXITCODE\r\n";
}

uint32_t familyIn(const std::wstring& made) {
    const auto list = listFrom(made);
    const auto family = list ? familyOf(_wtoi(list->build.c_str())) : 0;
    return std::ranges::find(kFamilies, family) == std::end(kFamilies) ? 0 : family;
}

std::wstring placeKey(Target target, uint32_t family) { return (target == Target::Share ? L"CopyShare" : target == Target::Folder ? L"CopyFolder" : L"CopyUsb") + std::to_wstring(family); }

// Windows 11 has a 22H2 too
std::wstring alwaysText(uint32_t family) { return L"Always do this for " + (family ? (family == 19041 ? L"Windows 10 " : L"") + versionsText(versionsOfFamily(family), L"and") : L"WIMs of this Windows"); }

bool hasPlace(const Choices& c, uint32_t family) { return c.always.contains({c.target, family}); }

Place placeFor(const Choices& c, uint32_t family) {
    if (const auto at = c.always.find({c.target, family}); at != c.always.end()) return at->second;
    return {c.target == Target::Share ? c.share : c.target == Target::Folder ? c.folder : L""};
}

void keepPlace(Choices& c, uint32_t family, const Place& place, bool always) {
    if (always && family && (c.target != Target::Usb || place.serial)) {
        c.always[{c.target, family}] = place;
        // It was the last one while it was typed. Now it is only for this Windows: a WIM of another one must not go there by an oversight
        for (auto last : {&c.share, &c.folder}) if (same(*last, place.dir)) last->clear();
    }
    else if (!hasPlace(c, family) && c.target != Target::Usb) (c.target == Target::Share ? c.share : c.folder) = place.dir;
}

bool isSaved(const Choices& c, uint32_t family, const Place& place) {
    const auto at = c.always.find({c.target, family});
    return at != c.always.end() && at->second.dir == place.dir && at->second.list == place.list && at->second.serial == place.serial && at->second.retire == place.retire && at->second.winpeScript == place.winpeScript;
}

void forgetPlace(Choices& c, uint32_t family, const Place& place) {
    c.always.erase({c.target, family});
    keepPlace(c, family, place, false);
}

std::wstring targetProblem(Target target, const std::wstring& typed) {
    if (target == Target::Usb && typed.empty()) return L"No USB drive is there. Plug one in.";
    if (target == Target::Usb && (typed.find(L':', 2) != typed.npos || typed.find(L"\\\\") == 2)) return L"This folder is not on the drive that is chosen above. Choose its drive there, and type only the folder, such as RepairWim.";
    if (target == Target::Share && !typed.starts_with(L"\\\\")) return L"Type the path of a share, such as \\\\server\\share\\RepairWim.";
    return folderProblem(typed);
}

std::wstring driveFor(const Place& place, const std::vector<Drive>& drives, const std::wstring& now) {
    if (!place.serial && !now.empty()) return now;        // one without a serial number is known by its letter only
    auto fits = [&](const Drive& d) { return !place.serial || d.serial == place.serial; };
    // shortcut: of two drives with the same serial number (one is a clone) the first is taken, until one is chosen by hand
    auto d = std::ranges::find_if(drives, [&](auto& x) { return x.root == now && fits(x); });
    if (d == drives.end()) d = std::ranges::find_if(drives, fits);
    return d == drives.end() ? L"" : d->root;
}

std::wstring driveProblem(const Place& place, const std::vector<Drive>& drives, const std::wstring& root) {
    if ((!place.serial && root.empty()) || std::ranges::any_of(drives, [&](auto& d) { return d.root == root && d.serial == place.serial; })) return L"";
    return (place.label.empty() ? L"The chosen USB drive" : L"The USB drive " + place.label) + L" is not plugged in. Plug it in, or choose another one.";
}

std::wstring withoutDrive(const std::wstring& dir) { return dir.size() > 2 && dir.compare(1, 2, L":\\") == 0 ? dir.substr(3) : dir; }

std::wstring onDrive(const std::wstring& typed, const std::wstring& root) {
    auto folder = cleanFolder(typed);
    if (!root.empty() && same(folder.substr(0, root.size()), root)) folder.erase(0, root.size());
    return folder.starts_with(L'\\') && !folder.starts_with(L"\\\\") ? folder.substr(1) : folder;
}

std::wstring pickedUsb(const std::wstring& picked, const std::vector<Drive>& drives, std::wstring& root, std::wstring& folder) {
    const auto d = std::ranges::find_if(drives, [&](auto& x) { return same(picked.substr(0, 3), x.root); });
    if (d == drives.end()) return L"This folder is not on a USB drive. Choose one that is, or choose Folder above instead of USB drive.";
    root = d->root, folder = onDrive(picked, root);
    return L"";
}

// ---------------------------------------------------------------- Words

std::wstring mbText(uint64_t bytes) {
    auto text = std::to_wstring(bytes / (1 << 20) + (bytes % (1 << 20) != 0));
    for (auto at = (ptrdiff_t)text.size() - 3; at > 0; at -= 3) text.insert(at, 1, L',');
    return text;
}

std::wstring dayText(const std::wstring& isoDate, const SYSTEMTIME& now) {
    int year = 0, month = 0, day = 0;
    if (swscanf_s(isoDate.c_str(), L"%d-%d-%d", &year, &month, &day) != 3 || month < 1 || month > 12) return isoDate;
    return dayAndMonth(day, month) + (year == now.wYear ? L"" : L" " + std::to_wstring(year));
}

std::wstring whenText(int64_t fileTime, const SYSTEMTIME& now) {
    FILETIME f{(DWORD)fileTime, (DWORD)(fileTime >> 32)};
    SYSTEMTIME utc, t;
    if (fileTime <= 0 || !FileTimeToSystemTime(&f, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t)) return L"";
    wchar_t hour[24];
    swprintf(hour, std::size(hour), L" %d:%02d %s", t.wHour % 12 ? t.wHour % 12 : 12, t.wMinute, t.wHour < 12 ? L"AM" : L"PM");
    const bool today = t.wYear == now.wYear && t.wMonth == now.wMonth && t.wDay == now.wDay;
    return (today ? L"Today" : dayAndMonth(t.wDay, t.wMonth) + (t.wYear == now.wYear ? L"" : L" " + std::to_wstring(t.wYear))) + hour;
}

std::wstring dayOf(const std::wstring& when) {
    const auto hour = when.find_last_of(L' ', when.find_last_of(L' ') - 1);
    return hour == when.npos ? when : when.substr(0, when.find_last_not_of(L' ', hour) + 1);
}

std::wstring lastedText(uint64_t ms) {
    auto count = [](uint64_t n, const wchar_t* what) { return std::to_wstring(n) + L" " + what + (n == 1 ? L"" : L"s"); };
    if (ms < 60'000) return count(std::max<uint64_t>(ms / 1000, 1), L"second");
    const auto minutes = ms / 60'000;
    if (minutes < 60) return count(minutes, L"minute");
    return count(minutes / 60, L"hour") + (minutes % 60 ? L" " + count(minutes % 60, L"minute") : L"");
}

std::wstring shortVersion(const std::wstring& v) {        // of Windows: build and number; of .NET: three parts
    size_t at = v.npos;
    for (int part = _wtoi(v.c_str()) >= 10000 ? 2 : 3; part-- && (at = v.find(L'.', at + 1)) != v.npos;) {}
    return v.substr(0, at);
}

bool isCatalogName(const std::wstring& file) {
    static const std::wregex named(L"_[0-9a-f]{40}\\.(msu|cab)$", std::regex::icase);
    return std::regex_search(file, named);
}

std::wstring fileOf(const std::wstring& path) { return path.substr(path.rfind(L'\\') + 1); }

std::wstring folderOf(const std::wstring& path) {
    auto cut = path.rfind(L'\\');
    if (cut == path.npos) return L"";
    return path.substr(0, cut + (cut == 2 && path[1] == L':'));                // "D:\" keeps its slash
}

}
