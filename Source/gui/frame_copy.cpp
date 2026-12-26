// Copy: the finished WIM to where the PCs can use it
#include "frame.h"
#include "dialogs.h"
#include "resource.h"
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace forge {

namespace {

bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }

void fill(HWND combo, const std::vector<std::wstring>& texts, int chosen) {
    bool differs = ComboBox_GetCount(combo) != (int)texts.size();
    for (int i = 0; !differs && i < (int)texts.size(); i++) {
        std::wstring old(ComboBox_GetLBTextLen(combo, i), L'\0');
        ComboBox_GetLBText(combo, i, old.data());
        differs = old != texts[i];
    }
    if (differs) {
        ComboBox_ResetContent(combo);
        for (auto& t : texts) ComboBox_AddString(combo, t.c_str());
    }
    if (ComboBox_GetCurSel(combo) != chosen) ComboBox_SetCurSel(combo, chosen);
}

}

void Frame::makeCopy() {
    auto& p = copy_;
    p.label(IDC_COPY_HINT, L"Copy the finished WIM to where your PCs can use it.", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.label(IDC_WIM_LABEL, L"WIM", {Tone::Mute, Font::Small});
    p.combo(IDC_WIM, L"WIM");
    p.label(IDC_WIM_MADE, L"", {Tone::Mute, Font::Text, true});
    p.button(IDC_TO_SHARE, Kind::Tile, Icon::Share, L"Network share");
    p.button(IDC_TO_FOLDER, Kind::Tile, Icon::Folder, L"Folder");
    p.button(IDC_TO_USB, Kind::Tile, Icon::Usb, L"USB drive");
    p.label(IDC_TO_LABEL, L"Copy to", {Tone::Mute, Font::Small});
    p.edit(IDC_TO, L"Copy to", L"\\\\server\\share\\RepairWim");
    p.combo(IDC_TO_DRIVE, L"Copy to");
    p.button(IDC_TO_BROWSE, Kind::Second, Icon::None, L"Browse...");
    p.button(IDC_COPY, Kind::Main, Icon::Copy, L"Copy");
    p.label(IDC_COPY_STATE, L"", {Tone::Mute, Font::Text, true});
    p.label(IDC_REPAIR, L"Repair a PC with it", {Tone::Ink, Font::Head});
    p.edit(IDC_DISM, L"Command to repair a PC", L"", ES_MULTILINE | ES_READONLY, Font::Code);
    p.label(IDC_DISM_HOW, L"Run it as administrator on the PC, then run sfc /scannow.", {Tone::Mute, Font::Text, true});
    p.layout = [this](int w, int h) { return layoutCopy(w, h); };
}

int Frame::layoutCopy(int w, int) {
    auto& p = copy_;
    const int all = w - 36, wide = std::min(all, 860), x = 18 + (all - wide) / 2, hint = p.height(IDC_COPY_HINT, all);
    int y = 12;
    p.put(IDC_COPY_HINT, 18, y, all, hint);
    y += hint + 13;
    p.put(IDC_WIM_LABEL, x, y, wide, 19);
    p.put(IDC_WIM, x, y + 23, wide, 36);
    y += 71;
    if (!made_.empty()) {
        const int made = p.height(IDC_WIM_MADE, wide);
        p.put(IDC_WIM_MADE, x, y - 6, wide, made);
        y += made + 8;
    }
    const int tile = (wide - 20) / 3;
    int at = x;
    for (int id : {IDC_TO_SHARE, IDC_TO_FOLDER, IDC_TO_USB}) p.put(id, at, y, tile, 94), at += tile + 10;
    y += 110;
    p.put(IDC_TO_LABEL, x, y, wide, 19);
    if (choices_.target == Target::Usb) p.put(IDC_TO_DRIVE, x, y + 23, wide, 36);
    else {
        const int browse = p.width(IDC_TO_BROWSE);
        p.field(IDC_TO, x, y + 23, wide - browse - 8);
        p.put(IDC_TO_BROWSE, x + wide - browse, y + 23, browse, 36);
    }
    y += 71;
    const int button = p.width(IDC_COPY), state = p.height(IDC_COPY_STATE, wide - button - 8), high = std::max(state, 36);
    p.put(IDC_COPY, x, y + (high - 36) / 2, button, 36);
    p.put(IDC_COPY_STATE, x + button + 8, y + (high - state) / 2, wide - button - 8, state);
    y += high + 22;
    p.put(IDC_REPAIR, x, y, wide, 24);
    y += 34;
    const int code = p.dip(textHeight(fontsOf(p.dpi()).code, p.text(IDC_DISM), p.px(wide - 26))) + 2;
    p.box(x, y, wide, code + 20, look::bar, dark() ? look::bar : look::line, 6);
    p.put(IDC_DISM, x + 12, y + 10, wide - 24, code);
    y += code + 20 + 14;
    p.put(IDC_DISM_HOW, x, y, wide, p.height(IDC_DISM_HOW, wide));
    return y + 40;
}

std::wstring Frame::target() const { return choices_.target == Target::Share ? choices_.share : choices_.target == Target::Folder ? choices_.folder : drive_; }

void Frame::showCopy() {
    auto& p = copy_;
    showing_ = true;                                      // what is set here is not a change by the user
    struct End { bool& b; ~End() { b = false; } } end{showing_};
    SYSTEMTIME now;
    GetLocalTime(&now);
    const bool copying = busy_ == Busy::Copy, still = !copying && !closing_;
    std::vector<std::wstring> texts;
    int chosen = -1;
    for (auto& w : wims_) {
        if (same(w.path, wim_)) chosen = (int)texts.size();
        const auto day = dayOf(whenText(w.written, now));
        texts.push_back(w.path + L"  (" + sizeText(w.bytes) + (day.empty() ? L"" : day == L"Today" ? L", made today" : L", made " + day) + L")");
    }
    fill(p.item(IDC_WIM), texts, chosen);
    p.text(IDC_WIM_MADE, made_);
    texts.clear();
    int drive = -1;
    for (auto& d : drives_) {
        if (d.root == drive_) drive = (int)texts.size();
        texts.push_back(textOf(d));
    }
    fill(p.item(IDC_TO_DRIVE), texts, drive);
    for (auto [id, its] : {std::pair{IDC_TO_SHARE, Target::Share}, {IDC_TO_FOLDER, Target::Folder}, {IDC_TO_USB, Target::Usb}}) {
        const bool on = choices_.target == its;
        if ((Button_GetCheck(p.item(id)) == BST_CHECKED) != on) Button_SetCheck(p.item(id), on);
        const auto style = GetWindowLongW(p.item(id), GWL_STYLE);              // the Tab key goes to the chosen one, the arrow keys to the others
        if (!!(style & WS_TABSTOP) != on) SetWindowLongW(p.item(id), GWL_STYLE, on ? style | WS_TABSTOP : style & ~WS_TABSTOP);
        p.enable(id, still);
    }
    const auto field = p.item(IDC_TO);
    if (choices_.target != Target::Usb && cleanFolder(p.text(IDC_TO)) != target()) p.text(IDC_TO, target());
    if (Edit_SetCueBannerText(field, choices_.target == Target::Share ? L"\\\\server\\share\\RepairWim" : L"E:\\Backup\\RepairWim"); !!(GetWindowLongW(field, GWL_STYLE) & ES_READONLY) == still) SendMessageW(field, EM_SETREADONLY, !still, 0);
    for (int id : {IDC_WIM, IDC_TO_DRIVE, IDC_TO_BROWSE}) p.enable(id, still);

    const auto problem = targetProblem(choices_.target, target());
    std::wstring state = copied_.empty() ? L"The copy is compared with the original afterwards." : copied_;
    Tone tone = copied_.empty() ? Tone::Mute : copiedTone_;
    bool can = still && busy_ == Busy::None && chosen >= 0;
    if (copying) {
        auto news = workers_[Heavy]->takeNews();
        state = stopping_ ? L"Stopping. This can take a moment..." : (news.step ? stepText(news.what.find(L'\\') == std::wstring::npos ? news.what : L"Comparing", news.done, news.total) : L"Copying...");
        tone = Tone::Mute;
    }
    else if (busy_ != Busy::None) state = L"Wait until the WIM is built.";
    else if (wims_.empty()) state = L"There is no WIM in " + choices_.saveIn + L" yet. Apply makes one.";
    else if (!problem.empty()) {
        can = false;
        if (copied_.empty() && !target().empty()) state = problem;
        if (copied_.empty() && choices_.target == Target::Usb) state = problem;
    }
    p.text(IDC_COPY_STATE, state);
    p.tone(IDC_COPY_STATE, tone);
    p.enable(IDC_COPY, can);
    const auto name = chosen >= 0 ? fileOf(wims_[chosen].path) : loaded_ ? wimName(choices_.naming, loaded_->edition, now) : L"WinSxS.wim";
    auto to = target().empty() ? choices_.target == Target::Share ? L"\\\\server\\share\\RepairWim" : choices_.target == Target::Folder ? L"E:\\Backup\\RepairWim" : L"F:\\" : target();
    p.text(IDC_DISM, dismFor(joinPath(to, name)));
    p.arrange();
    main_.enable(IDC_COPY_BAR, can);
}

void Frame::refreshWims() {
    auto found = std::make_shared<std::vector<WimFile>>();
    post(Light, [found, dir = choices_.saveIn, wim = wim_](Progress&) {
        *found = wimsIn(dir);
        if (!wim.empty() && std::ranges::none_of(*found, [&](auto& w) { return same(w.path, wim); }))          // the last one made, saved in another folder
            for (auto& w : wimsIn(folderOf(wim))) if (same(w.path, wim)) found->insert(found->begin(), w);
    }, [this, found](std::exception_ptr e) {
        if (e) return;
        wims_ = std::move(*found);
        if (std::ranges::none_of(wims_, [&](auto& w) { return same(w.path, wim_); })) wim_ = wims_.empty() ? L"" : wims_[0].path;
        lookAtWim();
    });
}

void Frame::lookAtWim() {
    made_.clear();
    if (wim_.empty()) return;
    auto made = std::make_shared<std::wstring>();
    post(Light, [made, wim = wim_](Progress& p) { *made = whatIsIn(wim, p); }, [this, made, wim = wim_](std::exception_ptr e) { if (!e && wim == wim_) made_ = *made; });
}

void Frame::refreshDrives() {
    auto found = std::make_shared<std::vector<Drive>>();
    post(Light, [found](Progress&) { *found = usbDrives(); }, [this, found](std::exception_ptr e) {
        if (e) return;
        drives_ = std::move(*found);
        if (std::ranges::none_of(drives_, [&](auto& d) { return d.root == drive_; })) drive_ = drives_.empty() ? L"" : drives_[0].root;
    });
}

void Frame::copy() {
    if (!IsWindowEnabled(copy_.item(IDC_COPY))) return;
    saveChoices(choices_);
    busy_ = Busy::Copy;
    copied_.clear();
    auto result = std::make_shared<Copied>();
    log(L"Copying " + wim_ + L" to " + target());
    post(Heavy, [this, result, wim = wim_, dir = target()](Progress& p) {
        *result = runCopy(wim, dir, p, [this](const Question& q) { return workers_[Heavy]->ask(q); });
        if (!result->refused) workers_[Heavy]->log(L"Copied and compared: " + result->file);
    }, [this, result](std::exception_ptr e) {
        busy_ = Busy::None;
        stopping_ = false;
        copied_ = wasCancelled(e) ? L"Stopped. No copy was made." : e ? L"Not copied. " + errorOf(e) : result->refused ? L"Not copied. Nothing was changed there." : L"Copied, and the copy was compared with the original.";
        copiedTone_ = e && !wasCancelled(e) ? Tone::Bad : e || result->refused ? Tone::Mute : Tone::Good;
        status_ = copied_.substr(0, copied_.find(L'.'));
        if (e && !wasCancelled(e)) log(copied_);
        refreshDrives();
    });
    show();
}

}
