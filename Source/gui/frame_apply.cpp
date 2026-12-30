// Apply: the name of the WIM, what will be done, and how it goes
#include "frame.h"
#include "dialogs.h"
#include "resource.h"
#include <windowsx.h>
#include <algorithm>
#include <filesystem>
#include <iterator>
#include <utility>

namespace forge {

namespace {

constexpr int kNoteIds[] = {IDC_NOTE_1, IDC_NOTE_2, IDC_NOTE_3, IDC_NOTE_4, IDC_NOTE_5};

SYSTEMTIME today() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return t;
}

}

void Frame::makeApply() {
    auto& p = apply_;
    p.label(IDC_APPLY_HINT, L"", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.label(IDC_CREATE_TAB, L"Create WIM");
    p.label(IDC_NAME_LABEL, L"Name", {Tone::Mute, Font::Small});
    p.edit(IDC_NAME, L"Name");
    p.label(IDC_PARTS_LABEL, L"Add to the name", {Tone::Mute, Font::Small});
    p.button(IDC_PART_DISPLAY, Kind::Check, Icon::None, L"Windows version");
    p.button(IDC_PART_EDITION, Kind::Check, Icon::None, L"Edition");
    p.button(IDC_PART_MMYY, Kind::Check, Icon::None, L"Date, MM-YY");
    p.button(IDC_PART_MMDDYY, Kind::Check, Icon::None, L"Date, MM-DD-YY");
    p.label(IDC_SAVE_LABEL, L"Save in", {Tone::Mute, Font::Small});
    p.edit(IDC_SAVE, L"Save in");
    p.button(IDC_SAVE_BROWSE, Kind::Second, Icon::None, L"Browse...");
    p.label(IDC_FILE_LABEL, L"The file will be", {Tone::Mute});
    p.label(IDC_FILE, L"", {Tone::Ink, Font::Text, true});
    p.label(IDC_KEPT_TAB, L"Temporary WinSxS folder");
    p.label(IDC_KEPT, L"", {Tone::Mute, Font::Text, true});
    p.label(IDC_RESULT, L"", {Tone::Ink, Font::Text, true});
    p.edit(IDC_REMARKS, L"Remarks", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL);
    p.button(IDC_DONE, Kind::Second, Icon::None, L"Done");
    p.button(IDC_TO_COPY, Kind::Main, Icon::None, L"Go to Copy");
    p.label(IDC_NOTES_TAB, L"Notes");
    for (int id : kNoteIds) p.label(id, L"", {Tone::Ink, Font::Text, true});
    p.label(IDC_STEPS_TAB, L"Steps");
    steps_ = &p.grid(IDC_STEPS, L"Steps", {{L"-"}, {L"", true, 230}}, 42);
    p.layout = [this](int w, int h) { return layoutApply(w, h); };
    showing_ = true;                                      // not a change by the user
    SetWindowTextW(p.item(IDC_NAME), choices_.naming.name.c_str());
    SetWindowTextW(p.item(IDC_SAVE), choices_.saveIn.c_str());
    showing_ = false;
}

int Frame::layoutApply(int w, int h) {
    auto& p = apply_;
    const int x = 18, wide = w - 36, hint = p.height(IDC_APPLY_HINT, wide);
    const bool two = wide >= 700;                         // in a narrow window the right side is below the left one
    const int left = two ? std::clamp((wide - 22) * 35 / 100, 270, 350) : wide, right = two ? wide - left - 22 : wide;
    int y = 12;
    p.put(IDC_APPLY_HINT, x, y, wide, hint);
    y += hint + 13;
    const int top = y;

    // The left side. In a low window the gaps are smaller, so that it needs no scroll bar
    const int file = p.height(IDC_FILE, left - 28), kept = p.height(IDC_KEPT, left - 28), full = 38 + 348 + file + 22 + 38 + 28 + kept, tight = std::clamp((full + top + 12 - h + 11) / 12, 0, 6);
    p.tab(IDC_CREATE_TAB, x, y);
    y += 38;
    const int form = y;
    y += 14;
    auto field = [&](int label, int id, int width) {
        p.put(label, x + 14, y, left - 28, 19);
        p.field(id, x + 14, y + 23, width);
        y += 59;
    };
    p.box(x, form, left, 14 + 59 + 12 - tight + 23 + 4 * (29 - tight / 2) + 9 - tight + 59 + 12 - tight + 22 + file + 14, look::card, kAllCorners & ~kTopLeft);
    field(IDC_NAME_LABEL, IDC_NAME, left - 28);
    y += 12 - tight;
    p.put(IDC_PARTS_LABEL, x + 14, y, left - 28, 19);
    y += 23;
    for (int id : {IDC_PART_DISPLAY, IDC_PART_EDITION, IDC_PART_MMYY, IDC_PART_MMDDYY}) p.put(id, x + 12, y, std::min(p.width(id), left - 28), 24), y += 29 - tight / 2;
    y += 9 - tight;
    const int browse = p.width(IDC_SAVE_BROWSE);
    p.put(IDC_SAVE_BROWSE, x + left - 14 - browse, y + 23, browse, 36);
    field(IDC_SAVE_LABEL, IDC_SAVE, left - 28 - browse - 8);
    y += 12 - tight;
    p.put(IDC_FILE_LABEL, x + 14, y, left - 28, 21);
    y += 22;
    p.put(IDC_FILE, x + 14, y, left - 28, file);
    y += file + 14 + 22 - tight;
    p.tab(IDC_KEPT_TAB, x, y);
    y += 38;
    p.box(x, y, left, kept + 28 - tight, look::card, kAllCorners & ~kTopLeft);
    p.put(IDC_KEPT, x + 14, y + 14 - tight / 2, left - 28, kept);
    const int leftEnd = y + kept + 28;

    // The right side
    const int rx = two ? x + left + 22 : x;
    y = two ? top : leftEnd + 22;
    if (result_) {
        const bool made = result_->end == BuildResult::End::Made;
        const int buttons = made ? p.width(IDC_DONE) + p.width(IDC_TO_COPY) + 24 : 0, text = p.height(IDC_RESULT, right - 14 - 28 - 14 - buttons), line = std::max(text, made ? 36 : 22);
        const auto remarks = p.text(IDC_REMARKS);
        const int more = remarks.empty() ? 0 : std::min(p.dip(textHeight(fontsOf(p.dpi()).text, remarks, p.px(right - 28 - 24 - 20))) + 4, 150);
        const int high = line + 28 + (more ? more + 24 : 0);
        p.box(rx, y, right, high, made ? look::good : look::wrong, dark() ? made ? look::good : look::wrong : look::line);
        p.box(rx + 14, y + 14 + (line - 15) / 2, 15, 15, made ? look::go : look::bad, kAllCorners, 8);
        p.put(IDC_RESULT, rx + 42, y + 14 + (line - text) / 2, right - 14 - 28 - 14 - buttons, text);
        if (made) {
            const int go = p.width(IDC_TO_COPY), done = p.width(IDC_DONE);
            p.put(IDC_TO_COPY, rx + right - 14 - go, y + 14 + (line - 36) / 2, go, 36);
            p.put(IDC_DONE, rx + right - 14 - go - 8 - done, y + 14 + (line - 36) / 2, done, 36);
        }
        if (more) {
            p.box(rx + 14, y + 14 + line + 8, right - 28, more + 16, look::field, dark() ? look::field : look::line, 7);
            ShowScrollBar(p.item(IDC_REMARKS), SB_VERT, more == 150);
            p.put(IDC_REMARKS, rx + 26, y + 14 + line + 16, right - 28 - 16, more);
        }
        y += high + 22;
    }
    if (!run_ || result_) {
        const int start = y;
        std::vector<std::pair<int, int>> notes;           // which, and its height
        for (int i = 0; i < (int)std::size(kNoteIds); i++) if (!p.text(kNoteIds[i]).empty()) notes.push_back({i, p.height(kNoteIds[i], right - 28 - 30)});
        if (!notes.empty() && !result_) {
            p.tab(IDC_NOTES_TAB, rx, y);
            y += 38;
            int all = 0;
            for (auto& [i, high] : notes) all += high + 20;
            p.box(rx, y, right, all, look::card, kAllCorners & ~kTopLeft);
            for (auto& [i, high] : notes) {
                if (y > start + 38) p.box(rx, y, right, 1, look::thin, look::thin, 0);
                p.icon(rx + 14, y + 11, 20, p.text(kNoteIds[i]).find(L" Only ") != std::wstring::npos ? Icon::Warning : Icon::Info);
                p.put(kNoteIds[i], rx + 44, y + 10, right - 58, high);
                y += high + 20;
            }
            y += 22;
        }
    }
    p.tab(IDC_STEPS_TAB, rx, y);
    y += 38;
    const int high = steps_->fullHeight() + 6;
    p.box(rx, y, right, high, look::card, kAllCorners & ~kTopLeft);
    p.put(IDC_STEPS, rx, y + 3, right - 1, high - 6);
    return std::max(leftEnd, y + high) + 12;
}

BuildOrder Frame::orderNow() const {
    BuildOrder o;
    if (!loaded_) return o;
    auto& l = *loaded_;
    o.work = l.work, o.image = l.image, o.edition = l.edition;
    o.temp = l.temp;
    if (startsFresh(l.in, added_)) o.fresh = l.temp, o.temp.clear();
    for (auto& u : l.in) o.in.push_back(u.file);
    std::error_code none;
    o.unpack = std::filesystem::temp_directory_path(none).wstring();
    for (auto& r : added_) o.updates.push_back(r.info);
    // The one of this edition is used again, or made anew
    if (choices_.keepDays && NoCaseEqual()(l.work, choices_.work)) for (auto& t : folders_)
        if (daysOld(t) >= choices_.keepDays && !NoCaseEqual()(t.path, l.place)) o.old.push_back(t);
    o.wim = joinPath(choices_.saveIn, wimName(choices_.naming, l.edition, today()));
    o.downloads = choices_.downloads, o.downloadDays = choices_.downloadDays;
    return o;
}

std::wstring Frame::applyProblem() const {
    if (!loaded_) return L"Load an edition first.";
    if (busy_ == Busy::Build) return L"It is running.";
    if (busy_ == Busy::Copy) return L"Wait until the copy is done, then press Process.";
    if (stopping_) return L"Stopping. This can take a moment...";
    if (planning_) return L"Reading the image...";
    if (looking_) return L"Looking into the updates...";
    if (dropping_) return L"Wait until the temporary folder is deleted, then press Process.";
    if (result_ && result_->end == BuildResult::End::Made) return L"The WIM is ready. Press Done, or go on to Copy.";
    if (auto why = nameProblem(wimName(choices_.naming, loaded_->edition, today())); !why.empty()) return L"Name: " + why;
    if (auto why = folderProblem(choices_.saveIn); !why.empty()) return L"Save in: " + why;
    return L"";
}

void Frame::changedOrder() {
    if (busy_ == Busy::Build) return;
    result_.reset();
    run_.reset();
}

void Frame::takeChoices() {
    choices_.naming.name = apply_.text(IDC_NAME);
    choices_.saveIn = cleanFolder(apply_.text(IDC_SAVE));
}

// Free on the disks that will be written to. On a worker, since one can be a server
void Frame::askSpace() {
    if (!loaded_) return;
    for (auto& need : spaceFor(orderNow(), loaded_->bytes)) {
        if (!folderProblem(need.dir).empty()) continue;
        auto free = std::make_shared<std::optional<uint64_t>>();
        post(Light, [free, dir = need.dir](Progress&) { *free = freeSpace(dir); }, [this, free, dir = need.dir](std::exception_ptr e) { if (!e) free_[dir] = *free; });
    }
}

void Frame::showApply() {
    auto& p = apply_;
    showing_ = true;                                      // what is set here is not a change by the user
    struct End { bool& b; ~End() { b = false; } } end{showing_};
    auto& n = choices_.naming;
    const auto now = today();
    const bool running = busy_ == Busy::Build, still = !running && !closing_;
    const auto why = applyProblem();
    p.text(IDC_APPLY_HINT, running ? L"You can leave this page. The work goes on." : why.empty() ? result_ ? L"Check the list, then press Process again." : L"Check the list, then press Process." : why);
    p.face(IDC_PART_DISPLAY, Icon::None, L"Windows version", windowsPart(loaded_->edition));
    p.face(IDC_PART_EDITION, Icon::None, L"Edition", shortEdition(loaded_->edition));
    p.face(IDC_PART_MMYY, Icon::None, L"Date, MM-YY", dateText(DatePart::MonthYear, now));
    p.face(IDC_PART_MMDDYY, Icon::None, L"Date, MM-DD-YY", dateText(DatePart::MonthDayYear, now));
    for (auto [id, on] : {std::pair{IDC_PART_DISPLAY, n.version == VersionPart::Display}, {IDC_PART_EDITION, n.edition}, {IDC_PART_MMYY, n.date == DatePart::MonthYear}, {IDC_PART_MMDDYY, n.date == DatePart::MonthDayYear}}) {
        if ((Button_GetCheck(p.item(id)) == BST_CHECKED) != on) Button_SetCheck(p.item(id), on);
        p.enable(id, still);
    }
    // Read-only, not disabled: a disabled field would be painted by Windows, and could not be read out
    for (int id : {IDC_NAME, IDC_SAVE}) if (const auto field = p.item(id); !!(GetWindowLongW(field, GWL_STYLE) & ES_READONLY) == still) SendMessageW(field, EM_SETREADONLY, !still, 0), p.tone(id, still ? Tone::Ink : Tone::Off);
    p.enable(IDC_SAVE_BROWSE, still);

    const auto order = run_ ? run_->order : orderNow();
    p.text(IDC_FILE, order.wim);
    const auto days = std::to_wstring(choices_.keepDays);
    p.text(IDC_KEPT, L"Kept after the build. You find it on Home, where you can open or delete it. " + (choices_.keepDays ? L"If it is still there after " + days + L" days, it is deleted before the next build." : L"It is deleted only by hand."));

    std::vector<std::wstring> notes;
    if (!running) notes = notesOf(order, spaceFor(order, loaded_->bytes), [this](const std::wstring& dir) { auto f = free_.find(dir); return f == free_.end() ? std::optional<uint64_t>() : f->second; });
    for (size_t i = 0; i < std::size(kNoteIds); i++) p.text(kNoteIds[i], i < notes.size() ? notes[i] : L"");
    if (result_) {
        std::wstring text = result_->main, list;
        if (result_->end == BuildResult::End::Made) {
            const auto count = result_->remarks.size();
            text = L"Finished " + (count ? L"in " + lastedText(result_->milliseconds) + L", with " + (count == 1 ? L"a remark" : std::to_wstring(count) + L" remarks") : L"without errors in " + lastedText(result_->milliseconds)) + L". " + fileOf(result_->wim) + L", " + sizeText(result_->bytes);
        }
        for (auto& r : result_->remarks) list += (list.empty() ? L"" : L"\r\n") + r;
        p.text(IDC_RESULT, text);
        p.text(IDC_REMARKS, list);
        p.enable(IDC_DONE, still);
    }
    p.text(IDC_STEPS_TAB, loaded_->image.inside + L" - " + loaded_->edition.name);
    showSteps();
    p.arrange();
}

void Frame::showSteps() {
    const auto steps = run_ ? run_->steps : stepsOf(orderNow(), loaded_->bytes);
    std::vector<GridRow> rows;
    for (size_t i = 0; i < steps.size(); i++) {
        GridRow g{steps[i].text};
        g.indent = 14;
        g.dot = run_ ? (Dot)(run_->states[i] + 1) : Dot::Waiting;
        if (!run_ && !i && !orderNow().temp.empty()) g.dot = Dot::Done;        // Load has done the first one
        auto right = steps[i].right;
        if (g.dot == Dot::Running) {
            const double part = run_ ? run_->part : 0;
            right = std::to_wstring((int)(part * 100)) + L" %";
            // What it is that has so many percent: a step has several rounds
            if (run_ && i && !run_->what.empty() && run_->what.find(L'\\') == std::wstring::npos) right = run_->what + L"  " + right;
            g.part = (int)(part * 1000);
        }
        g.cells = {{right, Tone::Mute}};
        rows.push_back(std::move(g));
    }
    steps_->set(std::move(rows));
}

// ---------------------------------------------------------------- Process

void Frame::process() {
    if (!loaded_ || !applyProblem().empty()) return;
    takeChoices();
    if (!saveChoices(choices_)) log(L"The settings cannot be written.");
    // A look at the disk first: it can be a server that does not answer
    auto there = std::make_shared<bool>(false);
    const auto order = orderNow();
    const auto wim = order.wim;
    post(Light, [this, there, order, place = loaded_->place](Progress& p) {
        guard({folderOf(order.wim)}, p);
        requireNotTemporary(folderOf(order.wim), place);
        *there = present(order.wim);
    }, [this, there, wim, number = loaded_->number](std::exception_ptr e) {
        if (wasCancelled(e)) return;
        dialog([this, there, wim, number, e] {
            if (e) return showText(window_, L"The WIM cannot be saved there.", errorOf(e), false);
            if (*there && !askUser(window_, {L"There is already a file of this name. Replace it?", wim + L"\n\nIt stays as it is until the new one is complete and checked."}, true)) return;
            if (!loaded_ || loaded_->number != number || !applyProblem().empty() || orderNow().wim != wim) return;                   // changed while the question was there
            result_.reset();
            run_ = Run{orderNow()};
            run_->order.replace = *there;
            run_->steps = stepsOf(run_->order, loaded_->bytes);
            run_->states.assign(run_->steps.size(), 0);
            build();
            show();
        });
    });
}

void Frame::build() {
    busy_ = Busy::Build;
    run_->best = 0;
    auto result = std::make_shared<BuildResult>();
    post(Heavy, [this, result, order = run_->order](Progress& p) {
        *result = runBuild(order, p, [this](const Question& q) { return workers_[Heavy]->ask(q); }, [this](size_t step, StepState state) {
            workers_[Heavy]->inWindow([this, step, state] {
                if (!run_ || step >= run_->states.size()) return;
                run_->states[step] = (int)state + 1;
                if (state == StepState::Running) run_->now = step, run_->part = 0, run_->what.clear();
                run_->best = std::max(run_->best, (double)percentOf(step + (state != StepState::Running), run_->steps.size(), 0));
                if (page_ == Page::Apply && !closing_) showSteps();
            });
        });
        // Here, so that it is in log.txt also if the window is closing
        std::wstring text = result->end == BuildResult::End::Made ? L"Made " + result->wim + L", " + sizeText(result->bytes) + L", in " + lastedText(result->milliseconds) : result->main;
        for (auto& r : result->remarks) text += L"\n" + r;
        workers_[Heavy]->log(text);
    }, [this, result](std::exception_ptr e) {
        if (e) result->end = wasCancelled(e) ? BuildResult::End::Stopped : BuildResult::End::Failed, result->main = L"No new WIM was made. " + errorOf(e);
        built(*result);
    });
}

void Frame::built(const BuildResult& r) {
    busy_ = Busy::None;
    stopping_ = false;
    result_ = r;
    result_->remarks.insert(result_->remarks.begin(), theirs_.begin(), theirs_.end());
    const bool made = r.end == BuildResult::End::Made;
    status_ = made ? L"Finished" : r.end == BuildResult::End::Stopped ? L"Stopped. No new WIM was made" : L"No new WIM was made";
    if (r.end == BuildResult::End::Stopped && run_) for (auto& s : run_->states) if (s == (int)StepState::Running + 1) s = 0;
    if (loaded_) {
        loaded_->temp = r.temp, loaded_->bytes = r.staged, loaded_->checkpoint = r.checkpoint;
        std::vector<UpdateInfo> in;
        for (auto& f : r.in) {
            auto is = [&](auto& u) { return NoCaseEqual()(u.file, f); };
            if (auto was = std::ranges::find_if(loaded_->in, is); was != loaded_->in.end()) in.push_back(*was);
            else if (auto added = std::ranges::find_if(run_->order.updates, is); added != run_->order.updates.end()) in.push_back(*added);
        }
        loaded_->in = std::move(in);
    }
    if (loaded_ && !r.temp.empty()) loaded_->place = r.temp;
    if (made) wim_ = r.wim, read_ = false, made_.clear(), copied_.clear(), refreshWims();              // what is on the page Copy is of the WIM before
    refreshTemps();
    askSpace();
}

}
