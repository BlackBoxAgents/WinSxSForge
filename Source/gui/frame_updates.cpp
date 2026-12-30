// Updates: what goes into the WIM, and what the image has already
#include "frame.h"
#include "dialogs.h"
#include "resource.h"
#include <algorithm>
#include <utility>

namespace forge {

void Frame::makeUpdates() {
    auto& p = updates_;
    p.label(IDC_UP_HINT, L"", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.label(IDC_UP_NOTE, L"", {Tone::Warn, Font::Text, true, DT_CENTER});
    p.label(IDC_UP_TAB, L"Updates");
    p.button(IDC_UP_FILE, Kind::Flat, Icon::File, L"File");
    p.button(IDC_UP_DIR, Kind::Flat, Icon::Folder, L"Directory");
    p.button(IDC_UP_DOWNLOAD, Kind::Flat, Icon::Download, L"Download");
    p.button(IDC_UP_SXS, Kind::Flat, Icon::Add, L"ISO .NET 3.5");
    ups_ = &p.grid(IDC_UPDATES, L"Updates to add", {{L"Name"}, {L"Article"}, {L"Build date"}, {L"Version"}, {L"Path", false, 190}, {L"Size (MB)", true}});
    p.label(IDC_UP_EMPTY, L"No updates added. You can also build without any: the WIM then has the image as it is.", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.label(IDC_PACKS_TAB, L"Existing packages");
    packs_ = &p.grid(IDC_PACKS, L"Existing packages", {{L"Name"}, {L"Version", false, 150}, {L"Status", false, 160}});
    p.layout = [this](int w, int h) { return layoutUpdates(w, h); };

    ups_->onSelect = [this](int row) { update_ = row; showFrame(); };
    ups_->onKey = [this](int key) { if (key == VK_DELETE && IsWindowEnabled(main_.item(IDC_UP_OFF))) takeOff(); };
    ups_->onMenu = [this](int, POINT at) { if (int chosen = menu(at, {{IDC_UP_WHERE, {Icon::Folder, L"Open file location"}}, {0, {}}, {IDC_UP_OFF, {Icon::Forget, L"Take off the list\tDel"}}, {IDC_UP_ERASE, {Icon::Bin, L"Delete the file..."}}})) command(chosen, BN_CLICKED); };
    packs_->onOpen = [this](int row) {
        auto rows = packRows(loaded_ && loaded_->details ? &*loaded_->details : nullptr, closedPacks_);
        if (row >= (int)rows.size() || rows[row].key.empty()) return;
        if (!closedPacks_.erase(rows[row].key)) closedPacks_.insert(rows[row].key);
        showUpdates();
    };
    packs_->onActivate = [this](int row) { if (packs_->rows()[row].open >= 0) packs_->onOpen(row); };
}

int Frame::layoutUpdates(int w, int h) {
    auto& p = updates_;
    const int x = 18, wide = w - 36, hint = p.height(IDC_UP_HINT, wide);
    int y = 12;
    p.put(IDC_UP_HINT, x, y, wide, hint);
    y += hint + 13;
    if (!p.text(IDC_UP_NOTE).empty()) {
        const int note = p.height(IDC_UP_NOTE, wide);
        p.put(IDC_UP_NOTE, x, y - 7, wide, note);
        y += note + 6;
    }
    // Two columns, 1.75 to 1. In a narrow window the second is below the first
    const bool two = wide >= 800;
    const int second = two ? std::max(300, (wide - 20) * 100 / 275) : wide, first = two ? wide - 20 - second : wide;
    int at = p.tab(IDC_UP_TAB, x, y) + 2;
    for (int id : {IDC_UP_FILE, IDC_UP_DIR, IDC_UP_DOWNLOAD, IDC_UP_SXS}) if (id != IDC_UP_SXS || (loaded_ && loaded_->image.iso)) p.put(id, at, y + 1, p.width(id), 36), at += p.width(id);
    const int top = y + 38, room = std::max(h - top - 24, 250);
    int end;
    if (added_.empty()) {
        const int text = p.height(IDC_UP_EMPTY, first - 40);
        p.box(x, top, first, end = text + 68, look::card, kAllCorners & ~kTopLeft);
        p.put(IDC_UP_EMPTY, x + 20, top + 34, first - 40, text);
    }
    else {
        end = std::min(ups_->fullHeight() + 26, two ? room : 300);             // 26: a scroll bar at the bottom in a narrow window
        p.box(x, top, first, end, look::card, kAllCorners & ~kTopLeft);
        p.put(IDC_UPDATES, x, top + 3, first - 1, end - 6);
    }
    const int left = two ? x + first + 20 : x, over = two ? y : top + end + 22;
    p.tab(IDC_PACKS_TAB, left, over);
    const int high = std::min(packs_->fullHeight() + 8, two ? room : 400);
    p.box(left, over + 38, second, high, look::card, kAllCorners & ~kTopLeft);
    p.put(IDC_PACKS, left, over + 41, second - 1, high - 6);
    return std::max(top + end, over + 38 + high) + 12;
}

void Frame::showUpdates() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    auto& p = updates_;
    const bool building = busy_ == Busy::Build, still = !closing_ && !building;
    const auto& versions = versionsOfFamily(familyOf(loaded_->edition.build));
    p.text(IDC_UP_HINT, building ? L"The WIM is being built from this list. It can be changed again after that."
                                 : L"Add the updates that go into the WIM. They must be for " + windowsName(loaded_->edition.build) + L" " + (versions.empty() ? versionOf(loaded_->edition) : versionsText(versions, L"or")) + L".");
    p.text(IDC_UP_NOTE, building ? L"" : checkpointHint(added_, loaded_->edition, loaded_->checkpoint && !startsFresh(loaded_->in, added_)));
    p.enable(IDC_UP_FILE, still);
    p.enable(IDC_UP_DIR, still);
    p.enable(IDC_UP_DOWNLOAD, still);
    p.enable(IDC_UP_SXS, still && loaded_->image.iso);
    std::vector<GridRow> shown;
    for (auto& r : added_) {
        auto& u = r.info;
        GridRow g{u.title.empty() ? fileOf(u.file) : u.title};
        g.cells = {{u.kb}, {dayText(u.date, now), Tone::Mute}, {shortVersion(u.version)}, {u.file, Tone::Mute}, {mbText(u.size)}};
        g.tip = u.title + (u.title.empty() ? L"" : L"\n") + u.file;
        shown.push_back(std::move(g));
    }
    ups_->set(std::move(shown));
    if (update_ >= (int)added_.size()) update_ = -1;
    ups_->select(update_);
    shown.clear();
    for (auto& r : packRows(loaded_->details ? &*loaded_->details : nullptr, closedPacks_)) {
        GridRow g{r.name};
        g.indent = r.level ? 40 : 12;
        if (!r.key.empty()) g.open = r.open;
        g.cells = {{r.version}, {r.status}};
        shown.push_back(std::move(g));
    }
    packs_->set(std::move(shown));
    p.arrange();
}

void Frame::addUpdateFiles(const std::vector<std::wstring>& files) {
    if (!loaded_) return;
    auto found = std::make_shared<Peeked>();
    looking_++;
    post(Light, [found, files, family = familyOf(loaded_->edition.build)](Progress& p) { *found = peekAll(files, family, p); }, [this, found, number = loaded_->number](std::exception_ptr e) {
        looking_--;
        if (wasCancelled(e) || !loaded_ || loaded_->number != number) return;
        if (e) return tell(L"The updates were not added.", errorOf(e));
        const auto selected = update_ >= 0 && update_ < (int)added_.size() ? added_[update_].info.file : L"";
        auto sorted = addUpdates(added_, std::move(*found), loaded_->details ? &*loaded_->details : nullptr, familyOf(loaded_->edition.build));
        auto row = std::ranges::find_if(added_, [&](auto& r) { return r.info.file == selected; });
        update_ = row == added_.end() ? -1 : (int)(row - added_.begin());
        if (sorted.added) changedOrder();
        tellMessages(messagesOf(sorted));
    });
    showFrame();
}

void Frame::addUpdateDirectory() {
    dialog([this] {
        auto dir = pickFolder(window_, L"Folder with updates", L"");
        if (dir.empty() || !loaded_) return;
        auto found = std::make_shared<UpdatesUnder>();
        looking_++;
        post(Light, [dir, found](Progress& p) { *found = updatesUnder(dir, p); }, [this, dir, found](std::exception_ptr e) {
            looking_--;
            if (wasCancelled(e)) return;
            if (e) return tell(L"The folder cannot be read.", errorOf(e));
            std::wstring unread;
            for (auto& u : found->unread) unread += (unread.empty() ? L"" : L"\n") + u;
            if (!unread.empty()) tell(L"Not all of this folder can be read. Updates in these folders are not added:", unread);
            if (!found->files.empty()) addUpdateFiles(found->files);
            else if (unread.empty()) tell(L"There are no .msu or .cab files in this folder or its subfolders.", dir);
        });
        show();
    });
}

void Frame::addIsoSxs() {
    if (!loaded_ || !loaded_->image.iso) return;
    auto extracted = std::make_shared<std::vector<std::wstring>>();
    const auto isoPath = loaded_->image.path;
    const auto dest = joinPath(joinPath(choices_.downloads, updatesFolder(loaded_->edition)), L"sxs");
    looking_++;
    post(Light, [isoPath, dest, extracted](Progress& p) { *extracted = extractIsoNetFx3(isoPath, dest, p); }, [this, extracted, number = loaded_->number](std::exception_ptr e) {
        looking_--;
        if (wasCancelled(e) || !loaded_ || loaded_->number != number) return;
        if (e) return tell(L"Could not read .NET Framework 3.5 from the ISO.", errorOf(e));
        if (extracted->empty()) return tell(L"No .NET Framework 3.5 package in this ISO.", L"sources\\sxs has no NetFx3 OnDemand CAB.");
        addUpdateFiles(*extracted);
    });
    showFrame();
}

void Frame::tellMessages(const std::vector<Message>& messages) {
    for (auto& m : messages) {
        std::wstring lines;
        for (auto& l : m.lines) lines += (lines.empty() ? L"" : L"\n") + l;
        log(m.text + L"\n" + lines);
        dialog([this, say = Say{m.title, m.text, L"", lines, m.warning ? Icon::Warning : Icon::Info}] { forge::show(window_, say); });
    }
}

void Frame::takeOff() {
    if (update_ < 0 || update_ >= (int)added_.size()) return;
    added_.erase(added_.begin() + update_);
    if (update_ >= (int)added_.size()) update_--;
    changedOrder();
    show();
}

bool Frame::canErase() const { return !closing_ && loaded_ && busy_ != Busy::Build && !looking_ && update_ >= 0 && update_ < (int)added_.size(); }

void Frame::eraseUpdate() {
    if (!canErase()) return;
    const auto no = L"The file is not deleted.";
    auto made = std::make_shared<std::vector<std::wstring>>();
    looking_++;                                           // nothing is built or loaded meanwhile
    post(Light, [made, work = choices_.work](Progress& p) { *made = filesInFolders(work, p); }, [this, no, made, u = added_[update_].info, number = loaded_->number](std::exception_ptr e) {
        looking_--;
        if (wasCancelled(e)) return;
        if (e) return tell(no, errorOf(e));
        // Again after the question: the lists can have changed while it was open
        auto still = [this, number, file = u.file] { return loaded_ && loaded_->number == number && busy_ != Busy::Build && !looking_ && !closing_ && std::ranges::any_of(added_, [&](auto& r) { return NoCaseEqual()(r.info.file, file); }); };
        auto why = [this, u](const std::vector<std::wstring>& in) { return whyNotDeleted(u, listedFiles({}, lists_, loaded_->store), in); };
        if (!still()) return;
        if (const auto text = why(*made); !text.empty()) return tell(no, text);
        dialog([this, no, u, still, why] {
            if (!still()) return;
            if (forge::show(window_, {L"Delete the file", L"Move this file to the Recycle Bin? It is taken off the list too.", L"", u.file, Icon::Warning, {{IDYES, L"Yes"}, {IDNO, L"No"}}, IDNO}) != IDYES) return;
            if (!still()) return tell(no, L"The list has changed, or something else has begun.");
            if (const auto text = why({}); !text.empty()) return tell(no, text);
            looking_++;
            auto moved = std::make_shared<bool>(true);
            post(Light, [window = window_, work = choices_.work, u, moved](Progress& p) {
                if (const auto text = whyNotDeleted(u, {}, filesInFolders(work, p)); !text.empty()) throw Error(utf8(text));
                *moved = toRecycleBin(window, u.file, true);
            }, [this, no, u, moved](std::exception_ptr e) {
                looking_--;
                if (wasCancelled(e)) return tell(no, L"It did not go to the Recycle Bin.");
                if (e) return tell(no, errorOf(e));
                const auto selected = update_ >= 0 && update_ < (int)added_.size() ? added_[update_].info.file : L"";
                auto drop = [&](std::vector<UpdateRow>& list) { std::erase_if(list, [&](auto& r) { return NoCaseEqual()(r.info.file, u.file); }); };
                drop(added_);
                for (auto& [store, known] : lists_) drop(known.list);          // another image can have been loaded meanwhile
                if (!NoCaseEqual()(selected, u.file)) for (size_t i = 0; i < added_.size(); i++) if (added_[i].info.file == selected) update_ = (int)i;
                update_ = std::min(update_, (int)added_.size() - 1);
                changedOrder();
                if (!*moved) tell(L"The file is not in the Recycle Bin.", binText(0, 1, {}, false, L"") + L"\n\n" + u.file);
            });
            showFrame();
        });
    });
    showFrame();
}

}
