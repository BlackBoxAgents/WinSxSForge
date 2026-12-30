// The window with the updates of the Microsoft Update Catalog: search, filters, downloads, and adding them to the build
#include "frame.h"
#include "components.h"
#include "dialogs.h"
#include "resource.h"
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <set>
#include <utility>

namespace forge {

namespace {

class DownloadSheet : public Sheet {
public:
    struct Hooks {
        std::function<void(std::function<void(Progress&)>, std::function<void(std::exception_ptr)>)> run;       // the first on the thread for the network, then the other here
        std::function<void()> stop;
        std::function<void(std::function<void(const std::wstring&)> failed)> explore;
        std::function<std::vector<FoundRow>(const std::vector<CatalogEntry>&, const std::vector<OnDisk>&)> rows;
        std::function<bool()> detailed;                   // whether it is known which updates the image has
        Downloads dir{L""};
        std::function<std::vector<std::wstring>()> keep;  // files on the lists of updates to add
        std::function<std::vector<std::wstring>(Progress&)> made;               // files that the temporary folders were made of. On the thread for the network
        int months = kDefaultMonths;                      // the default of the user
        std::function<bool(int)> keepMonths;              // saves another one. false: it cannot be written
        std::function<bool()> reading;                    // whether files are looked into that can still come on that list
    };
    DownloadSheet(HWND owner, const Edition& e, Hooks hooks)
        : Sheet(owner, L"Download updates - " + e.name + L" " + versionOf(e) + L" " + e.arch + L", build " + buildOf(e), 1330), windows_(windowsName(e.build) + (versionsOfFamily(familyOf(e.build)).size() == 1 ? L" " + versionOf(e) : L"")), family_(familyOf(e.build)), hooks_(std::move(hooks)) {}
    ~DownloadSheet() override { *open_ = false; }
    std::vector<std::wstring> chosen;                     // files to add
private:
    enum class Work { None, Search, Get, Enqueue, Check, Compare, Bin };
    static constexpr int kMonths[] = {3, kDefaultMonths, 12, 0}, kRow = 30, kHeading = -1, kOld = -2;             // kHeading, kOld: in lines_
    static constexpr int kBar[] = {IDC_DL_DEFAULT, IDC_DL_ALL, IDC_DL_NONE, 0, IDC_DL_VERIFY, IDC_DL_EXPLORE, IDC_DL_TWICE, IDC_DL_OLD};

    void make() override {
        auto& p = panel_;
        auto tool = [&](int id, Icon icon, const wchar_t* name) { p.button(id, Kind::Flat, icon, name); };
        tool(IDC_DL_DEFAULT, Icon::List, L"Default");
        tool(IDC_DL_ALL, Icon::All, L"Select all");
        tool(IDC_DL_NONE, Icon::Empty, L"Select none");
        tool(IDC_DL_VERIFY, Icon::Shield, L"Verify");
        tool(IDC_DL_EXPLORE, Icon::Folder, L"Explore");
        tool(IDC_DL_TWICE, Icon::Copy, L"Delete duplicates");
        tool(IDC_DL_OLD, Icon::Past, L"Superseded");
        tool(IDC_DL_REFRESH, Icon::Refresh, L"Refresh");
        auto months = p.combo(IDC_DL_MONTHS, L"Months");
        for (auto t : {L"Last 3 months", L"Last 6 months", L"Last 12 months", L"All months"}) ComboBox_AddString(months, t);
        ComboBox_SetCurSel(months, (int)(std::ranges::find(kMonths, hooks_.months) - kMonths));
        p.button(IDC_DL_MINE, Kind::Check, Icon::None, L"Make this my default");
        auto show = p.combo(IDC_DL_SHOW, L"State");
        for (auto t : {L"All", L"Not installed", L"Downloaded"}) ComboBox_AddString(show, t);
        ComboBox_SetCurSel(show, 1);
        Edit_SetCueBannerTextFocused(p.edit(IDC_DL_FIND, L"Search by KB number, build or name"), L"KB, build or name", TRUE);
        p.label(IDC_DL_COUNT, L"", {Tone::Mute});
        list_ = &p.grid(IDC_DL_LIST, L"Updates in the catalog", {{L"Update", false, 0, 110}, {L"Article"}, {L"Date"}, {L"Version"}, {L"Installed"}, {L"File"}, {L"Downloads folder", false, 270, 225}, {L"Size", true}}, kRow);
        list_->onOpen = [this](int line) { if (line >= 0 && line < (int)lines_.size() && lines_[line] == kOld) oldOpen_ = !oldOpen_, showRows(); };
        list_->onTick = [this](int line) { if (auto r = rowAt(line)) r->ticked = !r->ticked, touched_ = true, showRows(); };
        p.label(IDC_DL_STATE, L"", {Tone::Mute, Font::Text, true, DT_CENTER});
        p.label(IDC_DL_NOTE, L"", {Tone::Mute, Font::Text, true});
        p.label(IDC_DL_SUM, L"", {Tone::Mute});
        p.button(IDC_DL_ENQUEUE, Kind::Second, Icon::Add, L"Enqueue");
        p.button(IDC_DL_GET, Kind::Main, Icon::Download, L"Download");
        p.button(IDNO, Kind::Second, Icon::None, L"Close");
        SetTimer(window_, 1, 100, nullptr);
        find();
    }
    int arrange(int x, int y, int w) override {
        auto& p = panel_;
        const int top = y;
        int at = x - 8;
        for (int id : kBar) {
            if (!id) { p.box(at + 6, y + 5, 1, 26, look::line, look::line, 0), at += 13; continue; }
            const int wide = p.width(id);
            if (at + wide > x + w + 8) at = x - 8, y += 38;
            p.put(id, at, y, wide, 36);
            at += wide + 2;
        }
        const int refresh = p.width(IDC_DL_REFRESH);
        const bool fits = at + 13 + refresh <= x + w + 8;
        if (fits) p.box(at + 6, y + 5, 1, 26, look::line, look::line, 0), p.put(IDC_DL_REFRESH, at + 13, y, refresh, 36);
        y += 44;
        if (!fits) p.put(IDC_DL_REFRESH, x + w - refresh + 8, y, refresh, 36);             // on a small screen each row of buttons is one update less
        p.put(IDC_DL_MONTHS, x, y, 150, 36);
        const int mine = p.width(IDC_DL_MINE);
        const bool beside = w - 306 - mine - 16 - (fits ? 0 : refresh) >= 140;                     // else it has the place of the next filter, and those are below
        p.put(IDC_DL_MINE, x + 158, y + 4, mine, 28);
        const int show = beside ? x + 158 + mine + 16 : x, find = show + 148;
        if (!beside) y += 44;
        p.put(IDC_DL_SHOW, show, y, 140, 36);
        const int count = p.width(IDC_DL_COUNT), rest = x + w - find - (fits || !beside ? 0 : refresh);
        const bool counted = rest - count - 12 >= 140;    // the field needs the place more
        const int field = std::min(260, counted ? rest - count - 12 : rest);
        p.field(IDC_DL_FIND, find, y, field);
        if (counted) p.put(IDC_DL_COUNT, find + field + 12, y + 7, count, 22);
        y += 44;
        const int note = std::clamp(p.height(IDC_DL_NOTE, w), 22, 66), below = note + 6 + 10 + 36 + 16;           // a long note takes from the list, so that the window stays as high as it is
        const int high = std::clamp(room() - (y - top) - kHead - 16 - below, 36 + 4 * kRow + 6, 36 + 16 * kRow + 6 - (note - 22));
        p.box(x, y, w, high, look::card, dark() ? look::card : look::line, 7);
        if (lines_.empty()) p.put(IDC_DL_STATE, x + 40, y + 50, w - 80, high - 60);
        else p.put(IDC_DL_LIST, x + 1, y + 3, w - 2, high - 6);
        y += high + 6;
        p.put(IDC_DL_NOTE, x, y, w, note);
        y += note + 10;
        const int left = footer(x, y, w, {IDC_DL_ENQUEUE, IDC_DL_GET, IDNO});
        p.put(IDC_DL_SUM, x, y + 7, left - x, 22);
        return y + 36;
    }
    HWND focus() override { return panel_.item(IDC_DL_FIND); }
    void command(int id, int code) override {
        if ((code == CBN_SELCHANGE && (id == IDC_DL_MONTHS || id == IDC_DL_SHOW)) || (code == EN_CHANGE && id == IDC_DL_FIND)) return showRows();
        if (code != BN_CLICKED) return;
        switch (id) {
        case IDC_DL_DEFAULT: touched_ = false, tickDefault(found_, hooks_.months); return showRows();
        case IDC_DL_ALL: for (int n : lines_) if (n >= 0 && !std::ranges::count(old_, (size_t)n)) found_[n].ticked = found_[n].can(); touched_ = true; return showRows();
        case IDC_DL_NONE: for (auto& r : found_) r.ticked = false; touched_ = true; return showRows();
        case IDC_DL_MINE: return makeDefault();
        case IDC_DL_VERIFY: return verify();
        case IDC_DL_EXPLORE: return hooks_.explore([this, open = open_](const std::wstring& why) { if (*open) say(why, Tone::Bad); });
        case IDC_DL_TWICE: return twice();
        case IDC_DL_OLD: return superseded();
        case IDC_DL_REFRESH: return find();
        case IDC_DL_GET: return get(Work::Get);
        case IDC_DL_ENQUEUE: return get(Work::Enqueue);
        case IDNO:
            if (work_ == Work::None || work_ == Work::Search) return end(IDCANCEL);
            stopping_ = true;
            say(L"Stopping...");
            hooks_.stop();
            showRows();
        }
    }
    bool mayClose() override {
        if (work_ == Work::Bin) {                         // it ends after the file that is moved now, and says what is gone
            if (!stopping_) command(IDNO, BN_CLICKED);
            return false;
        }
        if (work_ != Work::Get && work_ != Work::Enqueue) return true;
        asking_ = true;
        const bool yes = bool(askUser(window_, stopQuestion(Busy::Download, false)));
        asking_ = false;
        auto ended = std::exchange(ended_, {});
        if (!yes && ended) ended();
        return yes;
    }
    void tick() override {
        if (hooks_.detailed() != detailed_ || hooks_.reading() != reading_) rebuild(), showRows();            // it was still being read when the window opened
        if (work_ != Work::Get && work_ != Work::Enqueue && work_ != Work::Check) return;
        const auto all = board_->all();
        const auto done = std::ranges::count_if(all, [](auto& r) { return r.second.stage == Stage::Done || r.second.stage == Stage::Failed; });
        if (!stopping_) say((work_ == Work::Check ? L"Verifying: " : work_ == Work::Get ? L"Downloading from Microsoft: " : L"Getting the updates ready: ") + std::to_wstring(done) + L" of " + std::to_wstring(all.size()) + L" done");
        showRows();
    }

    // Unchecked again, it is that of the program
    void makeDefault() {
        hooks_.months = Button_GetCheck(panel_.item(IDC_DL_MINE)) == BST_CHECKED && months() ? months() : kDefaultMonths;
        if (!hooks_.keepMonths(hooks_.months)) say(L"This default cannot be saved. It is used until the program is closed.", Tone::Bad);
        if (!touched_) tickDefault(found_, hooks_.months);
        showRows();
    }

    void say(const std::wstring& text, Tone tone = Tone::Mute) { panel_.text(IDC_DL_NOTE, text), panel_.tone(IDC_DL_NOTE, tone); }
    FoundRow* rowAt(int line) { return line >= 0 && line < (int)lines_.size() && lines_[line] >= 0 ? &found_[lines_[line]] : nullptr; }

    // work gets a board of its own. after: when this window is still open, with what it threw
    void start(Work what, const std::wstring& text, std::function<void(Board&, Progress&)> work, std::function<void(std::exception_ptr)> after) {
        work_ = what;
        stopping_ = false;
        board_ = std::make_shared<Board>();
        say(text);
        auto files = std::make_shared<std::vector<OnDisk>>();
        auto made = std::make_shared<std::vector<std::wstring>>();
        hooks_.run([files, made, read = hooks_.made, board = board_, dir = hooks_.dir, work = std::move(work)](Progress& p) {
            std::exception_ptr failed;
            try { work(*board, p); }
            catch (...) { failed = std::current_exception(); }
            try { *files = downloadsIn(dir), *made = read(p); }
            catch (...) { if (!failed) failed = std::current_exception(); }
            if (failed) std::rethrow_exception(failed);
        }, [this, files, made, after = std::move(after), open = open_](std::exception_ptr e) {
            if (!*open) return;
            auto ended = [this, files, made, after, e] {
                work_ = Work::None;
                stopping_ = false;
                files_ = *files, made_ = *made;
                rebuild();
                say(L"");
                after(e);
                showRows();
            };
            if (asking_) ended_ = ended;                  // after the question that is open
            else ended();
        });
        showRows();
    }
    void sayError(std::exception_ptr e, const wchar_t* stopped) { wasCancelled(e) ? say(stopped) : say(errorOf(e), Tone::Bad); }

    void find() {
        SYSTEMTIME now;
        GetLocalTime(&now);
        char today[16];
        sprintf_s(today, "%04d-%02d-%02d", now.wYear, now.wMonth, now.wDay);
        auto entries = std::make_shared<std::vector<CatalogEntry>>();
        auto odd = std::make_shared<std::vector<CatalogMonth>>();
        auto unknown = std::make_shared<std::vector<std::wstring>>();
        panel_.text(IDC_DL_STATE, L"Searching the Microsoft Update Catalog. This takes a few seconds...");
        start(Work::Search, entries_.empty() ? L"" : L"Searching the Microsoft Update Catalog...", [entries, odd, unknown, kept = kept_, until = std::string(today), family = family_](Board&, Progress& p) { *entries = findAll(family, until, p, {}, odd.get(), kept.get()), *unknown = findNewWindows(until.substr(0, 7), p); }, [this, entries, odd, unknown, until = std::string(today)](std::exception_ptr e) {
            bool wait = false;
            try { if (e) std::rethrow_exception(e); }
            catch (const CatalogBusy&) { wait = true; }
            catch (...) {}
            const auto clock = clockText(until, e ? entries_ : *entries, family_);
            empty_ = !e ? L"" : wasCancelled(e) ? L"The search was stopped." : errorOf(e) + (wait ? L" Then press Refresh: it asks only for what is missing." : L" Refresh tries it again.") + (clock.empty() ? L"" : L" " + clock);
            if (!e) {
                entries_ = std::move(*entries);
                damaged_.clear();                         // the user can have replaced a file
                rebuild();
                std::wstring missing;
                for (auto& text : {clock, emptyText(*odd, family_), newWindowsText(*unknown)}) if (!text.empty()) missing += (missing.empty() ? L"" : L" ") + text;
                const auto gone = goneText(*odd, family_);
                say((missing.empty() ? L"Each update repairs the PCs that are on its build. Uncheck those of builds that none of your PCs has. What is marked for other versions is not checked by itself, but Select all checks it too. Files are saved in " + hooks_.dir.dir + L" and verified after the download." : missing) + (gone.empty() ? L"" : L" " + gone), missing.empty() ? Tone::Mute : Tone::Warn);
            }
            else if (!entries_.empty()) say(empty_ + L" The list is the one from before.", Tone::Bad);
            showRows();
            if (wait) return;                             // its website would say the same
            try { if (e) std::rethrow_exception(e); }
            catch (const CatalogUnreadable& x) { if (offerCatalog(window_, wide(x.what()))) ShellExecuteW(window_, L"open", L"https://www.catalog.update.microsoft.com/", nullptr, nullptr, SW_SHOWNORMAL); }
            catch (...) {}
        });
    }

    void get(Work what) {
        std::vector<Wanted> all;
        for (auto& r : found_) if (r.ticked && (what == Work::Enqueue || r.file != FileState::Verified)) all.push_back({r.entry, r.path, r.file == FileState::Damaged, r.more});
        if (all.empty()) return;
        auto results = std::make_shared<std::vector<Fetched>>();
        start(what, L"", [all, results, dir = hooks_.dir](Board& board, Progress& p) { *results = fetchRows(all, dir, Fetch::Get, board, p); }, [this, what, results](std::exception_ptr e) {
            for (auto& r : *results) for (auto& f : r.files) damaged_.erase(f);
            if (e) return sayError(e, L"Stopped. The next download goes on from here.");
            const auto failed = std::ranges::count_if(*results, [](auto& r) { return !r.why.empty(); });
            const auto first = std::ranges::find_if(*results, [](auto& r) { return !r.why.empty(); });
            const auto of = std::to_wstring(failed) + L" of " + std::to_wstring(results->size()) + L" did not work. " + (failed == 1 ? first->why : L"Point at a row to read why.");
            if (failed) return say((what == Work::Enqueue ? L"Nothing was added: " : L"") + of, Tone::Bad);
            if (what == Work::Get) return say(L"Downloaded and verified. Press Enqueue to add what is checked to the build.", Tone::Good);
            for (auto& r : *results) for (auto& f : r.files) if (!std::ranges::count(chosen, f)) chosen.push_back(f);
            end(IDOK);
        });
    }

    void verify() {
        std::vector<Wanted> all;
        for (bool ticked : {true, false}) if (all.empty()) for (auto& r : found_) if (!r.path.empty() && (r.ticked || !ticked)) all.push_back({r.entry, r.path, false, r.more});
        if (all.empty()) return;
        auto results = std::make_shared<std::vector<Fetched>>();
        start(Work::Check, L"", [all, results, dir = hooks_.dir](Board& board, Progress& p) { *results = fetchRows(all, dir, Fetch::Check, board, p); }, [this, all, results](std::exception_ptr e) {
            if (e) return sayError(e, L"Stopped. What was verified until then stays verified.");
            size_t good = 0, bad = 0;
            for (size_t i = 0; i < all.size(); i++) {
                auto& r = (*results)[i];
                auto of = all[i].more;
                of.push_back(all[i].path);
                for (auto& f : of) if (std::ranges::count(r.files, f)) damaged_.erase(f);
                    else if (r.damaged) damaged_.insert(f);
                if (r.damaged) bad++;
                else if (r.why.empty()) good++;
            }
            rebuild();
            const auto unread = all.size() - good - bad;
            std::wstring text = good || !(bad || unread) ? std::to_wstring(good) + (good == 1 ? L" update is good. " : L" updates are good. ") : L"";
            if (bad) text += std::to_wstring(bad) + (bad == 1 ? L" is damaged: check it and press Download to replace it." : L" are damaged: check them and press Download to replace them.") + std::wstring(unread ? L" " : L"");
            if (unread) text += std::to_wstring(unread) + L" could not be verified. Point at the row to read why.";
            say(text, bad || unread ? Tone::Bad : Tone::Good);
        });
    }

    std::vector<std::wstring> keep() const {
        auto all = hooks_.keep();
        all.insert(all.end(), made_.begin(), made_.end());
        return all;
    }

    void twice() {
        auto files = std::make_shared<std::vector<std::wstring>>();
        start(Work::Compare, L"Looking for files with the same content...", [files, dir = hooks_.dir, keep = keep()](Board&, Progress& p) { *files = duplicatesIn(dir, keep, p); }, [this, files](std::exception_ptr e) {
            if (e) return sayError(e, L"Stopped. Nothing was deleted.");
            if (files->empty()) return say(L"There are no duplicates.");
            throwAway(*files, L"The same content stays in the folder once.");
        });
    }
    int months() const { return kMonths[std::max(ComboBox_GetCurSel(panel_.item(IDC_DL_MONTHS)), 0)]; }
    std::vector<std::wstring> oldFiles() const { return spared(supersededFiles(found_, old_)); }
    void superseded() { throwAway(oldFiles(), L"They are of updates that are not from the last " + std::to_wstring(months()) + L" months. Newer updates replace them on an updated PC. But PCs that are still on one of these builds cannot be repaired completely from a new WIM without them. Keep them if you have such PCs."); }

    std::vector<std::wstring> spared(std::vector<std::wstring> files) const {  // without those that are needed
        std::erase_if(files, [keep = keep()](auto& f) { return std::ranges::any_of(keep, [&](auto& k) { return NoCaseEqual()(k, f); }); });
        return files;
    }

    void throwAway(std::vector<std::wstring> files, const std::wstring& why) {
        files = spared(std::move(files));
        if (files.empty() || hooks_.reading()) return say(L"Nothing was deleted.");
        std::wstring names;
        for (auto& f : files) names += (names.empty() ? L"" : L"\n") + (NoCaseEqual()(folderOf(f), hooks_.dir.root) ? L"" : fileOf(folderOf(f)) + L"\\") + fileOf(f);
        if (!askUser(window_, {L"Move " + std::to_wstring(files.size()) + (files.size() == 1 ? L" file" : L" files") + L" to the Recycle Bin? " + why, names}, true)) return say(L"Nothing was deleted.");
        files = spared(std::move(files));                 // the list can have changed while the question was open
        if (hooks_.reading()) return say(L"Nothing was deleted.");
        struct Ended { size_t moved = 0, gone = 0; std::vector<std::wstring> stay; };
        auto ended = std::make_shared<Ended>();
        start(Work::Bin, L"Moving files to the Recycle Bin...", [files, ended, window = window_](Board&, Progress& p) {
            for (auto& f : files) {
                p.check();
                try { ++(toRecycleBin(window, f, true) ? ended->moved : ended->gone); }
                catch (const Cancelled&) { ended->stay.push_back(f); }
            }
        }, [this, ended](std::exception_ptr e) {
            const bool stopped = wasCancelled(e), failed = e && !stopped;
            say(binText(ended->moved, ended->gone, ended->stay, stopped, failed ? errorOf(e) : L""), failed || !ended->stay.empty() ? Tone::Bad : Tone::Mute);
        });
    }

    // From the catalog, the folder and the image. What the user has ticked stays
    void rebuild() {
        std::set<std::wstring> ticked;
        for (auto& r : found_) if (r.ticked) ticked.insert(r.entry.kb);
        detailed_ = hooks_.detailed(), reading_ = hooks_.reading();
        const bool had = !found_.empty();
        if (had) ticked_ = ticked;
        found_ = hooks_.rows(entries_, files_);
        for (auto& r : found_) {
            if (touched_) r.ticked = r.can() && ticked_.contains(r.entry.kb);
            if (r.file == FileState::Unverified && (damaged_.contains(r.path) || std::ranges::any_of(r.more, [&](auto& f) { return damaged_.contains(f); }))) r.file = FileState::Damaged;
        }
    }

    GridRow rowOf(const FoundRow& r, const std::map<std::wstring, RowProgress>& all) const {
        const bool busy = work_ != Work::None;
        const auto tone = r.can() ? Tone::Ink : Tone::Mute;
        GridRow g{r.title};
        g.indent = 24, g.tone = tone, g.tick = r.ticked, g.fixed = busy || !r.can();
        g.after = !r.other.empty() ? L"- " + r.other + (r.listed ? L", on the list" : L"") : r.listed ? L"- on the list" : r.installed ? L"" : r.older ? L"- older than the image" : L"";
        g.tip = r.title;
        if (!r.other.empty()) g.tip += L"\nIt is " + r.other + L", not for the version of the image. Check it if such PCs are repaired from this WIM.";
        if (r.listed) g.tip += L"\nIt is on the list of updates to add.";
        else if (!r.installed && r.older) g.tip += L"\nThe image has a newer one. To repair a PC that is still on this build, the WIM needs the files of this one.";
        else if (r.entry.kb == kCheckpointKb) g.tip += L"\nNewer updates build on it. It is downloaded with them.";
        else if (!r.coveredBy.empty()) g.tip += L"\n" + r.coveredBy + L" replaces it on a PC that is updated. To repair a PC that is still on this build, the WIM needs the files of this one.";
        const std::pair<Mark, const wchar_t*> files[] = {{Mark::None_, L"Not downloaded"}, {Mark::Question, L"Downloaded, not verified"}, {Mark::Good, L"Downloaded and verified"}, {Mark::Bad, L"Damaged. Download it again"}};
        auto state = r.file;
        GridCell place{r.path.empty() ? L"" : fileOf(r.path) + (r.more.empty() ? L"" : L" and " + std::to_wstring(r.more.size()) + L" more"), Tone::Mute};
        if (auto p = all.find(r.entry.kb); busy && p != all.end() && p->second.stage == Stage::Done) state = FileState::Verified, place.text = L"Verified";       // the folder is only read when all have ended
        else if (p != all.end() && (p->second.stage == Stage::Failed || (busy && p->second.stage < Stage::Done))) {
            auto text = barText(p->second);
            place = {text.first, Tone::Ink, Mark::None, p->second.total ? (int)(std::min(p->second.done, p->second.total) * 1000.0 / p->second.total) : 0, text.second, p->second.stage == Stage::Failed};
            if (place.failed) g.tip += L"\n" + p->second.why;
        }
        g.cells = {{r.entry.kb, tone}, {wide(r.entry.date).substr(width_ < 700 && r.entry.date.size() == 10 ? 5 : 0), Tone::Mute}, {r.version, tone}, r.installed ? GridCell{L"Already in the image", Tone::Mute, Mark::Tick} : GridCell{}, {files[(int)state].second, Tone::Mute, files[(int)state].first}, std::move(place), {r.entry.size ? sizeText(r.entry.size) : L"size not known", tone}};
        return g;
    }

    void showRows() {
        auto& p = panel_;
        const auto text = p.text(IDC_DL_FIND);
        const auto show = (Show)std::max(ComboBox_GetCurSel(p.item(IDC_DL_SHOW)), 0);
        auto shown = shownRows(found_, months(), show, text);
        old_ = supersededRows(found_, months(), show, text);
        std::erase_if(shown, [&](size_t n) { return std::ranges::count(old_, n) > 0; });           // a text finds them too
        const auto all = board_->all();
        lines_.clear();
        std::vector<GridRow> rows;
        for (bool net : {false, true}) {
            bool first = true;
            for (size_t n : shown) {
                if (found_[n].entry.dotnet != net) continue;
                if (std::exchange(first, false)) {
                    GridRow head{net ? L".NET Framework" : windows_ + L" - cumulative updates"};
                    head.tone = Tone::Mute;
                    rows.push_back(std::move(head)), lines_.push_back(kHeading);
                }
                rows.push_back(rowOf(found_[n], all)), lines_.push_back((int)n);
            }
        }
        if (!old_.empty()) {
            uint64_t bytes = 0;
            for (size_t n : old_) bytes += found_[n].entry.size;
            const bool searched = text.find_first_not_of(L' ') != text.npos, open = oldOpen_ || searched;      // what a text finds is not hidden
            GridRow head{L"Superseded, not from the last " + std::to_wstring(months()) + L" months - " + std::to_wstring(old_.size()) + (old_.size() == 1 ? L" update" : L" updates") + (bytes ? L", " + sizeText(bytes) : L"")};
            head.tone = Tone::Mute;
            if (!searched) head.open = open;
            head.tip = L"Newer updates replace these on a PC that is updated. A PC that is still on one of their builds needs them in the WIM.";
            rows.push_back(std::move(head)), lines_.push_back(kOld);
            if (open) for (size_t n : old_) rows.push_back(rowOf(found_[n], all)), lines_.push_back((int)n), shown.push_back(n);
        }
        list_->set(std::move(rows));
        const bool build = text.find(L'.') != text.npos && text.find_first_not_of(L"0123456789. ") == text.npos;
        if (work_ != Work::Search) p.text(IDC_DL_STATE, !found_.empty() ? std::wstring(L"No update fits these filters.") + (build ? L" The catalog has no build numbers of updates from before 22 July 2025. Search those by KB number." : L"") : !empty_.empty() ? empty_ : L"The catalog gave nothing for this Windows. Refresh asks again.");
        p.text(IDC_DL_COUNT, found_.empty() ? L"" : std::to_wstring(shown.size()) + L" of " + std::to_wstring(found_.size()) + L" updates");
        p.text(IDC_DL_SUM, found_.empty() ? L"" : checkedText(found_, shown));

        const bool idle = work_ == Work::None, any = std::ranges::any_of(found_, &FoundRow::ticked);
        p.face(IDNO, Icon::None, idle || work_ == Work::Search ? L"Close" : L"Stop");
        p.enable(IDNO, !stopping_);
        Button_SetCheck(p.item(IDC_DL_MINE), months() == hooks_.months);
        p.enable(IDC_DL_MINE, idle && months());
        for (int id : {IDC_DL_DEFAULT, IDC_DL_ALL, IDC_DL_NONE}) p.enable(id, idle && !found_.empty());
        p.enable(IDC_DL_VERIFY, idle && std::ranges::any_of(found_, [](auto& r) { return !r.path.empty(); }));
        p.enable(IDC_DL_TWICE, idle && !reading_ && files_.size() > 1);
        p.enable(IDC_DL_OLD, idle && !reading_ && !oldFiles().empty());
        p.enable(IDC_DL_REFRESH, idle);
        p.enable(IDC_DL_ENQUEUE, idle && any);
        p.enable(IDC_DL_GET, idle && std::ranges::any_of(found_, [](auto& r) { return r.ticked && r.file != FileState::Verified; }));
        if (auto f = GetFocus(); GetActiveWindow() == window_ && (!f || !IsWindowEnabled(f))) SetFocus(stopping_ ? p.item(IDC_DL_FIND) : p.item(IDNO));       // Windows takes it from what is disabled, and the keyboard would be nowhere
        p.arrange();
    }

    std::wstring windows_, empty_;                        // empty_: why the search found nothing
    uint32_t family_;
    Hooks hooks_;
    std::shared_ptr<CatalogKept> kept_ = std::make_shared<CatalogKept>();       // what a search read before it failed
    std::vector<CatalogEntry> entries_;                   // of all months, until the window closes or Refresh
    std::vector<OnDisk> files_;
    std::vector<std::wstring> made_;                      // of hooks_.made, read together with files_
    std::vector<FoundRow> found_;
    std::set<std::wstring> damaged_, ticked_;             // paths; numbers
    std::vector<int> lines_;                              // of the list: a row of found_, or kHeading, or kOld for the heading that opens
    std::vector<size_t> old_;                             // rows of found_ in the section Superseded
    bool oldOpen_ = false;
    Grid* list_ = nullptr;
    Work work_ = Work::None;
    bool stopping_ = false, asking_ = false, touched_ = false, detailed_ = false, reading_ = false;
    std::function<void()> ended_;                         // the work ended while a question was open
    std::shared_ptr<Board> board_ = std::make_shared<Board>();
    std::shared_ptr<bool> open_ = std::make_shared<bool>(true);
};

}

void Frame::openDownload() {
    if (!loaded_) return;
    dialog([this] {
        const auto number = loaded_ ? loaded_->number : 0;
        if (!number) return;
        auto here = [this, number] { return loaded_ && loaded_->number == number; };
        DownloadSheet::Hooks hooks;
        hooks.run = [this](auto work, auto after) { post(Net, std::move(work), std::move(after)); };
        hooks.stop = [this] { workers_[Net]->cancel(); };
        hooks.explore = [this, dir = joinPath(choices_.downloads, updatesFolder(loaded_->edition))](auto failed) { openFolder(dir, false, choices_.downloads, std::move(failed)); };
        hooks.rows = [this, here](auto& entries, auto& files) { return here() ? foundRows(entries, loaded_->edition, loaded_->details ? &*loaded_->details : nullptr, added_, files, choices_.months) : std::vector<FoundRow>(); };
        hooks.months = choices_.months;
        hooks.keepMonths = [this](int months) { choices_.months = months; return saveChoices(choices_); };
        hooks.detailed = [this, here] { return here() && loaded_->details.has_value(); };
        hooks.dir = {joinPath(choices_.downloads, updatesFolder(loaded_->edition)), choices_.downloads};
        hooks.keep = [this] { return listedFiles(added_, lists_, loaded_ ? loaded_->store : L""); };
        hooks.made = [work = choices_.work](Progress& p) { return filesInFolders(work, p); };
        hooks.reading = [this] { return looking_ > 0; };
        DownloadSheet sheet(window_, loaded_->edition, std::move(hooks));
        const bool add = sheet.run() == IDOK;
        if (jobs_[Net]) workers_[Net]->cancel();          // nobody waits for it any more
        if (!add || !here()) return;
        if (const auto files = notListed(sheet.chosen, added_); !files.empty()) addUpdateFiles(files);         // several updates need KB5043080: it is there after the first
    });
}

}
