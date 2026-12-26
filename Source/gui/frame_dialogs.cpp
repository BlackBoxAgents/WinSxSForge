// The menu at the top left with Settings, the report and About
#include "frame.h"
#include "diag.h"
#include "dialogs.h"
#include "resource.h"
#include "version.h"
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace forge {

namespace {

// ---------------------------------------------------------------- Settings

class SettingsSheet : public Sheet {
public:
    SettingsSheet(HWND owner, const Choices& c) : Sheet(owner, L"Settings"), choices(c), debug(debugOn()) {}
    Choices choices;
    bool debug;
private:
    static constexpr int kDays[] = {30, 60, 0}, kUnused[] = {0, 30, 90};
    static constexpr int kFields[] = {IDC_SET_WORK, IDC_SET_KEEP, IDC_SET_DOWNLOADS, IDC_SET_DAYS, IDC_SET_PROXY};

    void make() override {
        auto& p = panel_;
        const wchar_t* const names[] = {L"Work folder, for the temporary WinSxS", L"Delete temporary WinSxS folders after", L"Downloads folder", L"Delete unused downloads after", L"Proxy"};
        int n = 0;
        auto label = [&] { p.label(IDC_SET_LABELS + n, names[n], {Tone::Mute, Font::Small}); return std::wstring(names[n++]); };
        auto choice = [&](int id, std::initializer_list<const wchar_t*> texts, const int (&values)[3], int now) {
            auto c = p.combo(id, label());
            for (auto t : texts) ComboBox_AddString(c, t);
            ComboBox_SetCurSel(c, (int)(std::ranges::find(values, now) - values));
        };
        auto folder = [&](int id, const std::wstring& now) {
            SetWindowTextW(p.edit(id, label()), now.c_str());
            p.button(id + 1, Kind::Second, Icon::None, L"Browse...");
        };
        folder(IDC_SET_WORK, choices.work);
        choice(IDC_SET_KEEP, {L"30 days", L"60 days", L"Only by hand"}, kDays, choices.keepDays);
        folder(IDC_SET_DOWNLOADS, choices.downloads);
        choice(IDC_SET_DAYS, {L"Never", L"30 days", L"90 days"}, kUnused, choices.downloadDays);
        SetWindowTextW(p.edit(IDC_SET_PROXY, label(), L"Same as Windows"), choices.proxy.c_str());
        p.button(IDC_SET_DEBUG, Kind::Switch, Icon::None, L"Debug mode: more in the log, and a dump if the program crashes");
        Button_SetCheck(p.item(IDC_SET_DEBUG), debug);
        p.label(IDC_SET_PROBLEM, L"", {Tone::Bad, Font::Text, true});
        p.button(IDNO, Kind::Second, Icon::None, L"Cancel");
        p.button(IDOK, Kind::Main, Icon::None, L"OK");
        SendMessageW(window_, DM_SETDEFID, IDOK, 0);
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
        footer(x, y, w, {IDNO, IDOK});
        return y + 36;
    }
    HWND focus() override { return panel_.item(IDC_SET_WORK); }
    void command(int id, int code) override {
        if (code != BN_CLICKED) return;
        auto& p = panel_;
        if (id == IDNO) return end(IDCANCEL);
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
    enum { kSettings = 1, kReport, kLogs, kAbout };
    RECT r;
    GetWindowRect(main_.item(IDC_MENU), &r);
    switch (menu({r.left, r.bottom}, {{kSettings, {Icon::Settings, L"Settings"}}, {kReport, {Icon::File, L"Make a report..."}}, {kLogs, {Icon::Folder, L"Open the log folder"}}, {0, {}}, {kAbout, {Icon::Info, L"About WinSxSForge"}}})) {
    case kSettings: return settings();
    case kReport: return report();
    case kLogs: return openFolder(settingsDir(), false);
    case kAbout: return about();
    }
}

void Frame::settings() {
    dialog([this] {
        SettingsSheet sheet(window_, choices_);
        if (sheet.run() != IDOK) return;
        const auto old = choices_;
        auto& c = sheet.choices;                          // the fields of the pages can have changed since, so only what is set here
        choices_.work = c.work, choices_.downloads = c.downloads, choices_.proxy = c.proxy, choices_.keepDays = c.keepDays, choices_.downloadDays = c.downloadDays;
        bool ok = saveChoices(choices_);
        if (sheet.debug != debugOn()) {                   // only then: a choice that nobody made must not outlive the test builds
            ok = setDebug(sheet.debug) && ok;
            log(sheet.debug ? L"Debug mode is on" : L"Debug mode is off");
        }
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
