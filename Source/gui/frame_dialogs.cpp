// The menu at the top left with Settings, the report and About
#include "frame.h"
#include "diag.h"
#include "diagnose.h"
#include "dialogs.h"
#include "resource.h"
#include "version.h"
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace forge {

namespace {

// ---------------------------------------------------------------- The connection for an AI program

class AiSheet : public Sheet {                            // of its own: Settings is as high as many screens already
public:
    AiSheet(HWND owner, bool now) : Sheet(owner, L"AI connection", 640), on(now) {}
    bool on;
private:
    void make() override {
        auto& p = panel_;
        const bool never = isElevated();
        p.button(IDC_AI_ON, Kind::Switch, Icon::None, L"Let an AI program on this PC read what this program is doing (read only)");
        p.label(IDC_AI_NOTE, never ? L"This does not work while WinSxSForge runs as administrator. Close it, and start it without administrator rights."
            : L"What the AI reads goes to the company behind it: what runs here, the updates, the log and the settings. Names of people, PCs and servers are replaced as far as the program knows them, and only file names are left of paths. It cannot change or start anything. The switch is off again when the program starts the next time.", {Tone::Mute, Font::Text, true});
        std::wstring file(32768, L'\0');
        file.resize(GetModuleFileNameW(nullptr, file.data(), (DWORD)file.size()));
        p.label(IDC_AI_CLAUDE_LABEL, L"Set it up once in Claude Code, with this command", {Tone::Mute, Font::Small});
        p.edit(IDC_AI_CLAUDE, L"Command for Claude Code", L"", ES_READONLY);
        p.text(IDC_AI_CLAUDE, L"claude mcp add --scope user winsxsforge -- \"" + file + L"\" --ai");
        p.label(IDC_AI_JSON_LABEL, L"Or in the settings of another program, such as Claude Desktop", {Tone::Mute, Font::Small});
        p.edit(IDC_AI_JSON, L"JSON for other programs", L"", ES_READONLY);
        p.text(IDC_AI_JSON, L"{\"mcpServers\":{\"winsxsforge\":{\"command\":" + wide(jsonText(utf8(file))) + L",\"args\":[\"--ai\"]}}}");
        p.button(IDNO, Kind::Second, Icon::None, L"Cancel");
        p.button(IDOK, Kind::Main, Icon::None, L"OK");
        SendMessageW(window_, DM_SETDEFID, IDOK, 0);
        Button_SetCheck(p.item(IDC_AI_ON), on && !never);
        p.enable(IDC_AI_ON, !never);
    }
    int arrange(int x, int y, int w) override {
        auto& p = panel_;
        p.put(IDC_AI_ON, x - 2, y, std::min(p.width(IDC_AI_ON), w + 2), 28);
        y += 38;
        const int note = p.height(IDC_AI_NOTE, w);
        p.put(IDC_AI_NOTE, x, y, w, note);
        y += note + 16;
        if (checked()) for (int id : {IDC_AI_CLAUDE, IDC_AI_JSON}) p.put(id - 1, x, y, w, 19), p.field(id, x, y + 23, w), y += 69;
        footer(x, y, w, {IDNO, IDOK});
        return y + 36;
    }
    bool checked() { return Button_GetCheck(panel_.item(IDC_AI_ON)) == BST_CHECKED; }
    HWND focus() override { return panel_.item(IDC_AI_ON); }
    void command(int id, int code) override {
        if (code != BN_CLICKED) return;
        if (id == IDC_AI_ON) resize();
        if (id == IDNO) end(IDCANCEL);
        if (id == IDOK) on = checked(), end(IDOK);
    }
};

// ---------------------------------------------------------------- Settings

class SettingsSheet : public Sheet {
public:
    SettingsSheet(HWND owner, const Choices& c, bool aiNow) : Sheet(owner, L"Settings"), choices(c), debug(debugOn()), ai(aiNow) {}
    Choices choices;
    bool debug, ai;                                       // ai: only with debug
private:
    static constexpr int kDays[] = {30, 60, 0}, kUnused[] = {0, 30, 90}, kMonths[] = {3, 6, 12};
    static constexpr int kFields[] = {IDC_SET_WORK, IDC_SET_KEEP, IDC_SET_DOWNLOADS, IDC_SET_DAYS, IDC_SET_MONTHS, IDC_SET_PROXY};

    void make() override {
        auto& p = panel_;
        const wchar_t* const names[] = {L"Work folder, for the temporary WinSxS", L"Delete temporary WinSxS folders after", L"Downloads folder", L"Delete unused downloads after", L"Updates that the download window shows and checks by default", L"Proxy"};
        int n = 0;
        auto label = [&] { p.label(IDC_SET_LABELS + n, names[n], {Tone::Mute, Font::Small}); return std::wstring(names[n++]); };
        auto choice = [&](int id, std::initializer_list<const wchar_t*> texts) {
            auto c = p.combo(id, label());
            for (auto t : texts) ComboBox_AddString(c, t);
        };
        auto folder = [&](int id) {
            p.edit(id, label());
            p.button(id + 1, Kind::Second, Icon::None, L"Browse...");
        };
        folder(IDC_SET_WORK);
        choice(IDC_SET_KEEP, {L"30 days", L"60 days", L"Only by hand"});
        folder(IDC_SET_DOWNLOADS);
        choice(IDC_SET_DAYS, {L"Never", L"30 days", L"90 days"});
        choice(IDC_SET_MONTHS, {L"Last 3 months", L"Last 6 months", L"Last 12 months"});
        p.edit(IDC_SET_PROXY, label(), L"Same as Windows");
        p.button(IDC_SET_DEBUG, Kind::Switch, Icon::None, L"Debug mode: more in the log, and a dump if the program crashes");
        p.label(IDC_SET_PROBLEM, L"", {Tone::Bad, Font::Text, true});
        p.button(IDC_SET_RESET, Kind::Second, Icon::None, L"Back to the program's defaults");
        p.button(IDC_SET_AI, Kind::Second, Icon::None, L"AI connection...");
        p.button(IDNO, Kind::Second, Icon::None, L"Cancel");
        p.button(IDOK, Kind::Main, Icon::None, L"OK");
        SendMessageW(window_, DM_SETDEFID, IDOK, 0);
        fill(choices, debug);
    }
    void fill(const Choices& c, bool inDebug) {
        auto& p = panel_;
        auto select = [&](int id, const int (&values)[3], int now) { ComboBox_SetCurSel(p.item(id), (int)(std::ranges::find(values, now) - values)); };
        p.text(IDC_SET_WORK, c.work);
        p.text(IDC_SET_DOWNLOADS, c.downloads);
        p.text(IDC_SET_PROXY, c.proxy);
        select(IDC_SET_KEEP, kDays, c.keepDays);
        select(IDC_SET_DAYS, kUnused, c.downloadDays);
        select(IDC_SET_MONTHS, kMonths, c.months);
        Button_SetCheck(p.item(IDC_SET_DEBUG), inDebug);
    }
    int arrange(int x, int y, int w) override {
        auto& p = panel_;
        int n = 0;
        for (int id : kFields) {
            p.put(IDC_SET_LABELS + n++, x, y, w, 19);
            y += 23;
            const bool folder = id == IDC_SET_WORK || id == IDC_SET_DOWNLOADS;
            const int browse = folder ? p.width(id + 1) : 0;
            if (folder) p.field(id, x, y, w - browse - 8), p.put(id + 1, x + w - browse, y, browse, 36);
            else if (id == IDC_SET_PROXY) p.field(id, x, y, w);
            else p.put(id, x, y, w, 36);
            y += 46;
        }
        p.put(IDC_SET_DEBUG, x - 2, y, std::min(p.width(IDC_SET_DEBUG), w + 2), 28);
        y += 40;
        if (int high = p.height(IDC_SET_PROBLEM, w)) p.put(IDC_SET_PROBLEM, x, y, w, high), y += high + 10;
        p.put(IDC_SET_RESET, x, y, p.width(IDC_SET_RESET), 36);
        int used = p.width(IDC_SET_RESET);
        if (Button_GetCheck(p.item(IDC_SET_DEBUG)) == BST_CHECKED) p.put(IDC_SET_AI, x + used + 8, y, p.width(IDC_SET_AI), 36), used += 8 + p.width(IDC_SET_AI);
        if (footer(x, y, w, {IDNO, IDOK}) < x + used) footer(x, y += 46, w, {IDNO, IDOK});
        return y + 36;
    }
    HWND focus() override { return panel_.item(IDC_SET_WORK); }
    void command(int id, int code) override {
        if (code != BN_CLICKED) return;
        auto& p = panel_;
        if (id == IDNO) return end(IDCANCEL);
        if (id == IDC_SET_DEBUG) return resize();
        if (id == IDC_SET_AI) {
            AiSheet sheet(window_, ai);
            if (sheet.run() == IDOK) ai = sheet.on;
            return;
        }
        if (id == IDC_SET_RESET) return ai = false, fill(defaultChoices(), FORGE_TEST_BUILD), p.text(IDC_SET_PROBLEM, L""), resize();        // nothing is saved until OK
        if (id == IDC_SET_WORK_BROWSE || id == IDC_SET_DOWNLOADS_BROWSE) {
            auto folder = pickFolder(window_, id == IDC_SET_WORK_BROWSE ? L"Work folder" : L"Downloads folder", p.text(id - 1));
            if (!folder.empty()) p.text(id - 1, folder);
        }
        if (id != IDOK) return;
        choices.work = cleanFolder(p.text(IDC_SET_WORK));
        choices.downloads = cleanFolder(p.text(IDC_SET_DOWNLOADS));
        choices.proxy = p.text(IDC_SET_PROXY);
        choices.keepDays = kDays[ComboBox_GetCurSel(p.item(IDC_SET_KEEP))];
        choices.downloadDays = kUnused[ComboBox_GetCurSel(p.item(IDC_SET_DAYS))];
        choices.months = kMonths[ComboBox_GetCurSel(p.item(IDC_SET_MONTHS))];
        debug = Button_GetCheck(p.item(IDC_SET_DEBUG)) == BST_CHECKED;
        const auto why = settingsProblem(choices);
        if (why.empty()) return end(IDOK);
        p.text(IDC_SET_PROBLEM, why);
        resize();
    }
};

}

// ---------------------------------------------------------------- The menu at the top left

void Frame::mainMenu() {
    enum { kSettings = 1, kCheckLog, kReport, kLogs, kAbout };
    RECT r;
    GetWindowRect(main_.item(IDC_MENU), &r);
    switch (menu({r.left, r.bottom}, {{kSettings, {Icon::Settings, L"Settings"}}, {kCheckLog, {Icon::Find, L"Check a repair log..."}}, {kReport, {Icon::File, L"Make a report..."}}, {kLogs, {Icon::Folder, L"Open the log folder"}}, {0, {}}, {kAbout, {Icon::Info, L"About WinSxSForge"}}})) {
    case kSettings: return settings();
    case kCheckLog: return checkLog();
    case kReport: return report();
    case kLogs: return openFolder(settingsDir(), false);
    case kAbout: return about();
    }
}

void Frame::checkLog() {
    dialog([this] {
        auto wims = pickFiles(window_, L"Repair WIM to check", L"Windows repair WIM (*.wim)", L"*.wim", false);
        if (wims.empty()) return;
        auto logs = pickFiles(window_, L"CBS or DISM log from the PC", L"Log files (*.log, *.txt)", L"*.log;*.txt", false);
        if (logs.empty()) return;
        auto text = std::make_shared<std::wstring>();
        post(Light, [wim = wims[0], logFile = logs[0], text](Progress& p) {
            *text = formatLogCheck(checkRepairLog(wim, logFile, p));
        }, [this, wim = wims[0], logFile = logs[0], text](std::exception_ptr e) {
            if (wasCancelled(e)) return;
            if (e) return tell(L"The log could not be checked.", errorOf(e));
            dialog([this, title = L"Repair log check: " + fileOf(logFile), body = *text] {
                forge::show(window_, {L"Repair log check", title, L"", body, Icon::Info});
            });
        });
    });
}

void Frame::settings() {
    dialog([this] {
        SettingsSheet sheet(window_, choices_, ai_ != nullptr);
        if (sheet.run() != IDOK) return;
        const auto old = choices_;
        auto& c = sheet.choices;                          // the fields of the pages can have changed since, so only what is set here
        choices_.work = c.work, choices_.downloads = c.downloads, choices_.proxy = c.proxy, choices_.keepDays = c.keepDays, choices_.downloadDays = c.downloadDays, choices_.months = c.months;
        bool ok = saveChoices(choices_);
        if (sheet.debug != debugOn()) {                   // only then: a choice that nobody made must not outlive the test builds
            ok = setDebug(sheet.debug) && ok;
            log(sheet.debug ? L"Debug mode is on" : L"Debug mode is off");
        }
        if (const bool on = sheet.debug && sheet.ai; on != (ai_ != nullptr)) setAi(on);
        if (choices_.proxy != old.proxy) setProxy(choices_.proxy);
        if (choices_.work != old.work) folders_.clear(), refreshTemps();
        if (choices_.downloads != old.downloads) post(Light, [this, dir = choices_.downloads](Progress& p) { requireNotTemporary(dir); guard({dir}, p); }, [this, now = choices_.downloads, before = old.downloads](std::exception_ptr e) {
            if (!e || wasCancelled(e) || choices_.downloads != now) return;
            choices_.downloads = before;
            saveChoices(choices_);
            tell(L"The downloads folder stays as it was.", errorOf(e));
        });
        askSpace();
        show();
        if (!ok) throw Error("The settings cannot be written. They count until the program is closed.");
    });
}

void Frame::about() {
    dialog([this] {
        forge::show(window_, {L"About", L"WinSxSForge " + wide(FORGE_VERSION_TEXT) + (FORGE_TEST_BUILD ? L", test build" : L""), L"Builds a WIM that DISM can repair Windows from.", L"", Icon::Logo});
    });
}

// On this thread, so that it also works while a job hangs
void Frame::report() {
    dialog([this] {
        const bool with = !dumps().empty() && askUser(window_, {L"Put the crash dumps in too?", L"They show best where the program crashed. But they are pieces of its memory: names of users, PCs and folders can be in them, and cannot be taken out."});
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t name[64];
        swprintf(name, std::size(name), L"WinSxSForge-report-%04d%02d%02d-%02d%02d.zip", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        auto file = pickSave(window_, L"Save the report", name);
        if (file.empty()) return;
        auto old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        struct End { HCURSOR c; ~End() { SetCursor(c); } } end{old};
        makeReport(file, choices_.work, {}, with);
        showText(window_, L"The report is saved. Look into it before you send it to anyone.", file, true);
    });
}

}
