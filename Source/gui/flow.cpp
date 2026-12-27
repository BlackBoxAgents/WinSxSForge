#include "flow.h"
#include "components.h"
#include "folder.h"
#include "model.h"
#include "source.h"
#include "wimbuild.h"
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

Choices loadChoices() {
    Choices c;
    auto folder = [](const wchar_t* setting, const std::wstring& name) { auto f = loadSetting(setting); return folderProblem(f).empty() ? f : defaultFolder(name); };
    // Not "Downloads" and "Folder": up to 0.9.2 those could be folders of a repair source, and files are deleted here
    c.work = folder(L"WorkFolder", L"Work");
    c.downloads = folder(L"DownloadsFolder", kDownloads);
    c.saveIn = folder(L"SaveIn", L"WIM");
    try { (void)rootFromChoice(c.work); }
    catch (const Error&) { c.work = defaultFolder(L"Work"); }
    if (same(c.work, c.downloads)) c.downloads = defaultFolder(kDownloads);
    c.proxy = loadSetting(L"Proxy");
    c.keepDays = numberFrom(L"KeepDays", {30, 60, 0});
    c.downloadDays = numberFrom(L"DownloadDays", {0, 30, 90});
    if (auto parts = loadSetting(L"NameParts"); !parts.empty()) {
        auto has = [&](const wchar_t* part) { return parts.find(part) != parts.npos; };
        c.naming = {loadSetting(L"Name"), has(L"display") || has(L"build") ? VersionPart::Display : VersionPart::None, has(L"edition"),
                    has(L"mm-yy") ? DatePart::MonthYear : has(L"mm-dd-yy") ? DatePart::MonthDayYear : DatePart::None};
    }
    auto target = loadSetting(L"CopyTo");
    c.target = target == L"folder" ? Target::Folder : target == L"usb" ? Target::Usb : Target::Share;
    c.share = loadSetting(L"CopyShare");
    c.folder = loadSetting(L"CopyFolder");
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
            {L"KeepDays", std::to_wstring(c.keepDays)}, {L"DownloadDays", std::to_wstring(c.downloadDays)}, {L"Name", c.naming.name}, {L"NameParts", parts},
            {L"CopyTo", c.target == Target::Share ? L"share" : c.target == Target::Folder ? L"folder" : L"usb"}, {L"CopyShare", c.share}, {L"CopyFolder", c.folder}})
        ok = saveSetting(name, value) && ok;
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

bool sameUpdate(const UpdateInfo& a, const UpdateInfo& b) { return same(a.file, b.file) || (!a.package.empty() && same(a.package, b.package) && a.version == b.version); }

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
    std::ranges::stable_sort(list, {}, &UpdateRow::order);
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

std::vector<FoundRow> foundRows(const std::vector<CatalogEntry>& entries, const Edition& edition, const ImageDetails* details, const std::vector<UpdateRow>& list, const std::vector<OnDisk>& files) {
    // An image tells no date of its .NET updates. Microsoft gives newer ones higher numbers
    auto numberOf = [](const std::wstring& kb) { return _wtoi(kb.c_str() + std::min(kb.find_first_of(L"0123456789"), kb.size())); };
    int net = 0;
    if (details) for (auto& i : details->updates) if (i.state == PackageState::Installed && i.name.starts_with(L"Package_for_DotNetRollup")) net = std::max(net, numberOf(i.kb));
    const auto versions = catalogVersionsOf(edition);
    // Only the newest updates of 24H2 and later have a build number in their title. For the others, what the image has tells how old it is
    std::string since;
    if (details) for (auto& e : entries) if (!e.dotnet && std::ranges::any_of(details->updates, [&](auto& i) { return i.kb == e.kb && i.state == PackageState::Installed; })) since = std::max(since, e.date);
    // Windows 10 can have .NET 4.8 or 4.8.1, with an update for each and one for both
    static const std::wregex framework(L"\\.NET Framework ([0-9., and]+) for Windows");
    auto netOf = [](const CatalogEntry& e) { std::wsmatch m; return e.dotnet && std::regex_search(e.title, m, framework) ? m[1].str() : L""; };
    const bool ten = familyOf(edition.build) == 19041;
    // Titles from before 2025-07-22 have no build number. An update is older than each one that came later
    auto below = [&](const CatalogEntry& e) {
        uint32_t next = UINT32_MAX;
        for (auto& o : entries) if (!o.dotnet && o.ubr && o.date > e.date) next = std::min(next, o.ubr);
        return next;
    };
    std::vector<FoundRow> rows;
    static const std::wregex named(L",?( [Vv]ersion)? (\\d\\dH\\d|2004)\\b");    // all rows are for the version of the image, whatever the first title of an update names
    for (auto e : entries) {
        if (e.kb == kCheckpointKb) e.ubr = checkpointOfFamily(familyOf(edition.build));
        if (!e.versions.empty() && std::ranges::none_of(versions, [&](auto& v) { return std::ranges::count(e.versions, v) > 0; })) continue;
        FoundRow r{e, std::regex_replace(titleOf({e}), named, L""), e.ubr ? std::to_wstring(edition.build) + L"." + std::to_wstring(e.ubr) : L""};
        r.installed = (e.ubr && e.ubr == edition.spBuild) || (details && std::ranges::any_of(details->updates, [&](auto& i) { return i.kb == e.kb && i.state == PackageState::Installed; }));
        r.older = !r.installed && (e.dotnet ? numberOf(e.kb) < net : e.ubr ? e.ubr < edition.spBuild : !e.date.empty() && (below(e) <= edition.spBuild || e.date < since));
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
        const FoundRow* newest = nullptr;
        for (auto& r : rows) if (isOne(r) && !r.entry.preview && (!newest || before(*newest, r))) newest = &r;
        if (newest) for (auto& r : rows) if (isOne(r) && r.entry.kb != kCheckpointKb && before(r, *newest)) r.coveredBy = newest->entry.kb;
    }
    tickDefault(rows);
    return rows;
}

void tickDefault(std::vector<FoundRow>& rows) {
    for (auto& r : rows) r.ticked = false;
    for (auto i : shownRows(rows, kDefaultMonths, Show::NotInstalled, L"")) rows[i].ticked = rows[i].can() && !(rows[i].entry.dotnet && rows[i].entry.title.find(L"Windows 10") != std::wstring::npos && rows[i].entry.title.find(L"4.8.1") != std::wstring::npos);
}

std::vector<size_t> shownRows(const std::vector<FoundRow>& rows, int months, Show show, std::wstring text) {
    auto monthOf = [](const FoundRow& r) { return r.entry.date.size() < 7 ? 0 : std::atoi(r.entry.date.c_str()) * 12 + std::atoi(r.entry.date.c_str() + 5); };
    int newest = 0;
    for (auto& r : rows) newest = std::max(newest, monthOf(r));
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
        const int month = monthOf(r);
        const bool now = !months || !month || month > newest - months;         // 0: the catalog gave no date
        const bool kind = show == Show::All || (show == Show::Downloaded ? r.file != FileState::None : !r.installed);
        if (text.empty() ? now && kind : lower(r.entry.kb + L" " + r.title).find(text) != text.npos || hasBuild(r)) shown.push_back(i);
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

std::wstring monthsText(std::vector<CatalogMonth> months) {                    // "2026-08, 2026-11 to 2027-01"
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

std::wstring emptyText(const std::vector<CatalogMonth>& all, const std::vector<std::wstring>& versions) {
    std::wstring nothing;
    std::vector<CatalogMonth> late;
    for (auto& m : all) if (std::ranges::count(versions, m.version) && !m.gone) {
        if (m.month.empty()) nothing += (nothing.empty() ? L"" : L", ") + m.version;
        else late.push_back(m);
    }
    if (!late.empty()) nothing += (nothing.empty() ? L"" : L", ") + monthsText(late);
    return nothing.empty() ? L"" : L"The catalog gave nothing for " + nothing + L". Refresh asks again.";
}

std::wstring goneText(const std::vector<CatalogMonth>& all, const std::vector<std::wstring>& versions) {
    std::vector<CatalogMonth> gone;
    for (auto& m : all) if (std::ranges::count(versions, m.version) && m.gone) gone.push_back(m);
    return gone.empty() ? L"" : L"Microsoft no longer offers the updates of " + monthsText(gone) + L".";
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

std::vector<std::wstring> supersededFiles(const std::vector<FoundRow>& rows) {
    std::vector<std::wstring> files;
    auto filesOf = [](const FoundRow& r) { auto all = r.more; if (!r.path.empty()) all.insert(all.begin(), r.path); return all; };
    std::vector<std::wstring> needed;                     // two updates can have a file in common
    for (auto& r : rows) if (r.coveredBy.empty() || r.listed) std::ranges::move(filesOf(r), std::back_inserter(needed));
    for (auto& r : rows) if (!r.coveredBy.empty() && !r.listed) for (auto& f : filesOf(r)) if (!std::ranges::count(needed, f) && !std::ranges::count(files, f)) files.push_back(f);
    return files;
}

std::vector<std::wstring> listedFiles(const std::vector<UpdateRow>& now, const std::map<std::wstring, KnownList>& others, const std::wstring& but) {
    std::vector<std::wstring> files;
    for (auto& u : now) files.push_back(u.info.file);
    for (auto& [store, known] : others) if (store != but) for (auto& u : known.list) files.push_back(u.info.file);
    return files;
}

std::vector<std::wstring> notListed(std::vector<std::wstring> files, const std::vector<UpdateRow>& list) {
    std::erase_if(files, [&](auto& f) { return std::ranges::any_of(list, [&](auto& u) { return same(u.info.file, f) || (isCatalogName(f) && same(fileOf(u.info.file), fileOf(f))) || (u.info.kb == kCheckpointKb && lower(fileOf(f)).find(lower(kCheckpointKb)) != std::wstring::npos); }); });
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
    return std::ranges::any_of(in, [&](auto& i) { return std::ranges::none_of(list, [&](auto& u) { return sameUpdate(u.info, i); }); });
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

std::wstring targetProblem(Target target, const std::wstring& typed) {
    if (target == Target::Usb) return typed.empty() ? L"No USB drive is there. Plug one in." : L"";
    if (target == Target::Share && !typed.starts_with(L"\\\\")) return L"Type the path of a share, such as \\\\server\\share\\RepairWim.";
    return folderProblem(typed);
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
