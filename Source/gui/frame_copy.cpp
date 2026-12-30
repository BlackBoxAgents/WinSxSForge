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
    p.combo(IDC_TO_DRIVE, L"Copy to");
    p.label(IDC_TO_DIR_LABEL, L"Folder on the drive", {Tone::Mute, Font::Small});
    p.edit(IDC_TO, L"Copy to", L"\\\\server\\share\\RepairWim");
    p.button(IDC_TO_BROWSE, Kind::Second, Icon::None, L"Browse...");
    p.button(IDC_WITH_LIST, Kind::Check, Icon::None, L"Also copy the list of patches");
    p.button(IDC_RETIRE, Kind::Check, Icon::None, L"Then remove older WIMs of this Windows and edition there (asks first)");
    p.button(IDC_WITH_WINPE, Kind::Check, Icon::None, L"Also write Repair-OfflineWinPE.ps1 beside the WIM");
    p.button(IDC_ALWAYS, Kind::Check, Icon::None, alwaysText(0));
    p.button(IDC_FORGET_PLACE, Kind::Second, Icon::None, L"Forget the saved place");
    p.button(IDC_COPY, Kind::Main, Icon::Copy, L"Copy");
    p.label(IDC_COPY_STATE, L"", {Tone::Mute, Font::Text, true});
    p.label(IDC_REPAIR, L"Repair a PC with it", {Tone::Ink, Font::Head});
    p.combo(IDC_DISM_MODE, L"Repair mode");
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
    if (choices_.target == Target::Usb) {
        p.put(IDC_TO_DRIVE, x, y + 23, wide, 36);
        y += 71;
        p.put(IDC_TO_DIR_LABEL, x, y, wide, 19);
    }
    const int browse = p.width(IDC_TO_BROWSE);
    p.field(IDC_TO, x, y + 23, wide - browse - 8);
    p.put(IDC_TO_BROWSE, x + wide - browse, y + 23, browse, 36);
    y += 71;
    p.put(IDC_WITH_LIST, x - 2, y - 4, std::min(p.width(IDC_WITH_LIST), wide + 2), 28);
    y += 30;
    p.put(IDC_RETIRE, x - 2, y - 4, std::min(p.width(IDC_RETIRE), wide + 2), 28);
    y += 30;
    p.put(IDC_WITH_WINPE, x - 2, y - 4, std::min(p.width(IDC_WITH_WINPE), wide + 2), 28);
    y += 30;
    const int always = std::min(p.width(IDC_ALWAYS), wide + 2);
    p.put(IDC_ALWAYS, x - 2, y - 4, always, 28);
    if (hasPlace(choices_, family_)) {
        const int forget = p.width(IDC_FORGET_PLACE);
        const bool beside = always + 12 + forget <= wide;
        if (!beside) y += 32;
        p.put(IDC_FORGET_PLACE, beside ? x + always + 12 : x, y - 4, forget, 28);
    }
    y += 36;
    const int button = p.width(IDC_COPY), state = p.height(IDC_COPY_STATE, wide - button - 8), high = std::max(state, 36);
    p.put(IDC_COPY, x, y + (high - 36) / 2, button, 36);
    p.put(IDC_COPY_STATE, x + button + 8, y + (high - state) / 2, wide - button - 8, state);
    y += high + 22;
    const int modeW = std::min(240, wide / 2);
    p.put(IDC_REPAIR, x, y + 6, wide - modeW - 8, 24);
    p.put(IDC_DISM_MODE, x + wide - modeW, y, modeW, 36);
    y += 44;
    const int code = p.dip(textHeight(fontsOf(p.dpi()).code, p.text(IDC_DISM), p.px(wide - 26))) + 2;
    p.box(x, y, wide, code + 20, look::bar, dark() ? look::bar : look::line, 6);
    p.put(IDC_DISM, x + 12, y + 10, wide - 24, code);
    y += code + 20 + 14;
    p.put(IDC_DISM_HOW, x, y, wide, p.height(IDC_DISM_HOW, wide));
    return y + 40;
}

std::wstring Frame::target() const { return choices_.target != Target::Usb ? place_.dir : drive_.empty() ? L"" : joinPath(drive_, place_.dir); }
std::wstring Frame::typedPlace() const { return choices_.target == Target::Usb ? onDrive(copy_.text(IDC_TO), drive_) : cleanFolder(copy_.text(IDC_TO)); }

void Frame::changePlace() {
    always_ = isSaved(choices_, family_, place_);         // another one counts for one copy, and the saved one stays
    keepPlace(choices_, family_, place_, false);
}

void Frame::showPlace() {
    std::tuple of{wim_, choices_.target, family_};
    if (of == placeOf_) return;                           // what the user typed for this copy stays
    placeOf_ = std::move(of);
    place_ = placeFor(choices_, family_);
    always_ = hasPlace(choices_, family_);
    showDrive();
}

void Frame::showDrive() {
    if (choices_.target != Target::Usb) return;
    if (!place_.serial) place_.serial = chosen_.serial, place_.label = chosen_.label;            // the user goes on with the same drive, also if it is not there now
    const bool first = !place_.serial && drive_.empty();
    drive_ = driveFor(place_, drives_, drive_);
    if (first || driveProblem(place_, drives_, drive_).empty()) takeDrive();
}

void Frame::takeDrive() {
    if (const auto d = std::ranges::find(drives_, drive_, &Drive::root); choices_.target == Target::Usb && d != drives_.end()) place_.serial = d->serial, place_.label = d->name, chosen_ = place_;
}

void Frame::showCopy() {
    auto& p = copy_;
    showing_ = true;                                      // what is set here is not a change by the user
    struct End { bool& b; ~End() { b = false; } } end{showing_};
    SYSTEMTIME now;
    GetLocalTime(&now);
    const bool copying = busy_ == Busy::Copy, still = !copying && !closing_, known = still && read_;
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
    if (typedPlace() != place_.dir) p.text(IDC_TO, place_.dir);
    if (Edit_SetCueBannerText(field, choices_.target == Target::Share ? L"\\\\server\\share\\RepairWim" : choices_.target == Target::Folder ? L"E:\\Backup\\RepairWim" : L"At the top of the drive"); !!(GetWindowLongW(field, GWL_STYLE) & ES_READONLY) == known) SendMessageW(field, EM_SETREADONLY, !known, 0);
    p.enable(IDC_WIM, still);
    for (int id : {IDC_TO_DRIVE, IDC_TO_BROWSE}) p.enable(id, known);

    p.face(IDC_ALWAYS, Icon::None, alwaysText(family_));
    for (auto [id, on] : {std::pair{IDC_WITH_LIST, place_.list}, {IDC_RETIRE, place_.retire}, {IDC_WITH_WINPE, place_.winpeScript}, {IDC_ALWAYS, always_}}) if ((Button_GetCheck(p.item(id)) == BST_CHECKED) != on) Button_SetCheck(p.item(id), on);
    p.enable(IDC_FORGET_PLACE, known);
    p.enable(IDC_ALWAYS, known && family_ && (always_ || (targetProblem(choices_.target, target()).empty() && (choices_.target != Target::Usb || place_.serial))));
    p.enable(IDC_WITH_LIST, known && !made_.empty());
    p.enable(IDC_RETIRE, known && !made_.empty());
    p.enable(IDC_WITH_WINPE, known);
    fill(p.item(IDC_DISM_MODE), {L"Online Windows", L"WinPE offline (USB)", L"Offline mounted WIM"}, (int)repairMode_);
    p.enable(IDC_DISM_MODE, still);

    auto problem = choices_.target == Target::Usb ? driveProblem(place_, drives_, drive_) : L"";
    if (problem.empty()) problem = targetProblem(choices_.target, target());
    std::wstring state = copied_.empty() ? L"The copy is compared with the original afterwards." : copied_;
    Tone tone = copied_.empty() ? Tone::Mute : copiedTone_;
    bool can = known && busy_ == Busy::None && chosen >= 0;
    if (copying) {
        auto news = workers_[Heavy]->takeNews();
        state = stopping_ ? L"Stopping. This can take a moment..." : (news.step ? stepText(news.what.find(L'\\') == std::wstring::npos ? news.what : L"Comparing", news.done, news.total) : L"Copying...");
        tone = Tone::Mute;
    }
    else if (busy_ != Busy::None) state = L"Wait until the WIM is built.";
    else if (wims_.empty()) state = L"There is no WIM in " + choices_.saveIn + L" yet. Apply makes one.";
    else if (!read_) state = L"Reading what is in the WIM...", tone = Tone::Mute;
    else if (!problem.empty()) {
        can = false;
        if (copied_.empty() && !target().empty()) state = problem;
        if (copied_.empty() && choices_.target == Target::Usb) state = problem;
    }
    p.text(IDC_COPY_STATE, state);
    p.tone(IDC_COPY_STATE, tone);
    p.enable(IDC_COPY, can);
    const auto name = chosen >= 0 ? fileOf(wims_[chosen].path) : loaded_ ? wimName(choices_.naming, loaded_->edition, now) : L"WinSxS.wim";
    auto to = target().empty() ? choices_.target == Target::Share ? L"\\\\server\\share\\RepairWim" : choices_.target == Target::Folder ? L"E:\\Backup\\RepairWim" : joinPath(L"F:\\", place_.dir) : target();
    p.text(IDC_DISM, dismCommandFor(repairMode_, joinPath(to, name)));
    p.text(IDC_DISM_HOW, dismHelpFor(repairMode_));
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
        if (e) return lookAtWim();
        wims_ = std::move(*found);
        if (std::ranges::none_of(wims_, [&](auto& w) { return same(w.path, wim_); })) wim_ = wims_.empty() ? L"" : wims_[0].path;
        lookAtWim();
    });
}

void Frame::lookAtWim() {
    made_.clear();
    read_ = wim_.empty();
    if (read_) { family_ = 0; return showPlace(); }
    auto made = std::make_shared<std::wstring>();
    post(Light, [made, wim = wim_](Progress& p) { *made = whatIsIn(wim, p); }, [this, made, wim = wim_](std::exception_ptr e) {
        if (wim != wim_) return;                          // another one is read already
        if (!e) made_ = *made;
        read_ = true;
        family_ = familyIn(made_);
        showPlace();
    });
}

void Frame::refreshDrives() {
    auto found = std::make_shared<std::vector<Drive>>();
    post(Light, [found](Progress&) { *found = usbDrives(); }, [this, found](std::exception_ptr e) {
        if (e) return;
        drives_ = std::move(*found);
        showDrive();
    });
}

void Frame::copy() {
    if (!IsWindowEnabled(copy_.item(IDC_COPY))) return;
    saveChoices(choices_);
    busy_ = Busy::Copy;
    copied_.clear();
    auto result = std::make_shared<Copied>();
    log(L"Copying " + wim_ + L" to " + target());
    post(Heavy, [this, result, wim = wim_, dir = target(), list = place_.list && !made_.empty(), retire = place_.retire && !made_.empty(), winpe = place_.winpeScript, root = choices_.target == Target::Usb ? drive_ : L"", serial = place_.serial, window = window_](Progress& p) {
        *result = runCopy(wim, dir, p, [this](const Question& q) { return workers_[Heavy]->ask(q); }, list, [&] { if (!root.empty()) requireDrive(root, serial); }, retire, winpe, [window](const std::wstring& f) { return toRecycleBin(window, f, true); });
        if (!result->refused) workers_[Heavy]->log(L"Copied and compared: " + result->file);
    }, [this, result](std::exception_ptr e) {
        busy_ = Busy::None;
        stopping_ = false;
        std::wstring summary = result->list.empty() ? L"Copied, and the copy was compared with the original." : L"Copied with its list of patches. Both copies were compared with the originals.";
        if (!result->retired.empty()) summary += L" Removed " + std::to_wstring(result->retired.size()) + (result->retired.size() == 1 ? L" older WIM." : L" older WIMs.");
        if (!result->script.empty()) summary += L" Wrote Repair-OfflineWinPE.ps1.";
        copied_ = wasCancelled(e) ? L"Stopped. No copy was made." : e ? L"Not copied. " + errorOf(e) : result->refused ? L"Not copied. Nothing was changed there." : summary + (result->remark.empty() ? L"" : L" " + result->remark);
        copiedTone_ = e && !wasCancelled(e) ? Tone::Bad : e || result->refused ? Tone::Mute : Tone::Good;
        status_ = copied_.substr(0, copied_.find(L'.'));
        if ((e && !wasCancelled(e)) || !result->remark.empty()) log(copied_);
        refreshDrives();
    });
    show();
}

}
