// Home: the images, the temporary folders, and what Load begins
#include "frame.h"
#include "dialogs.h"
#include "resource.h"
#include <algorithm>
#include <utility>

namespace forge {

namespace {

bool same(const std::wstring& a, const std::wstring& b) { return NoCaseEqual()(a, b); }

SYSTEMTIME today() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return t;
}

std::wstring joined(const std::vector<std::wstring>& lines) {
    std::wstring all;
    for (auto& l : lines) all += (all.empty() ? L"" : L"\n") + l;
    return all;
}

}

void Frame::makeHome() {
    auto& p = home_;
    p.label(IDC_HOME_HINT, L"", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.label(IDC_IMAGES_TAB, L"Images");
    p.button(IDC_ADD_FILE, Kind::Flat, Icon::File, L"File");
    p.button(IDC_ADD_DIR, Kind::Flat, Icon::Folder, L"Directory");
    p.edit(IDC_FILTER, L"Filter", L"type here to filter");
    p.label(IDC_TEMPS_TAB, L"Temporary WinSxS");
    p.button(IDC_WORK, Kind::Flat, Icon::Right, choices_.work);
    p.tone(IDC_WORK, Tone::Mute);
    temps_ = &p.grid(IDC_TEMPS, L"Temporary WinSxS folders", {{L""}, {L"Build"}, {L"Status", false, 420, 225}, {L"Size (MB)", true}, {L"Last change", true}});
    p.label(IDC_LIST_TAB, L"Read-only");
    list_ = &p.grid(IDC_LIST, L"Images", {{L"", false, 0, 180}, {L"Build"}, {L"Status", false, 420}, {L"Size (MB)", true}, {L"Last change", true}});
    p.label(IDC_LIST_EMPTY, L"", {Tone::Mute, Font::Text, true, DT_CENTER});
    p.layout = [this](int w, int h) { return layoutHome(w, h); };

    temps_->onSelect = [this](int row) {
        temp_ = row >= 0 && row < (int)folders_.size() ? folders_[row].path : L"";
        if (row >= 0) key_.clear(), list_->select(-1);
        showFrame();
    };
    list_->onSelect = [this](int row) {
        key_ = row >= 0 && row < (int)rows_.size() ? rows_[row].key : L"";
        if (row >= 0) temp_.clear(), temps_->select(-1);
        showFrame();
    };
    list_->onOpen = [this](int row) {
        auto r = rows_[row];
        if (r.kind == RowKind::File) images_.images[r.image].open = !r.open;
        if (r.kind == RowKind::Folder) { if (r.open) images_.closed.insert(r.folder); else std::erase_if(images_.closed, [&](auto& c) { return same(c, r.folder); }); }
        showHome();
    };
    list_->onActivate = [this](int row) {
        if (rows_[row].kind == RowKind::Edition) { if (!rows_[row].loaded && IsWindowEnabled(main_.item(IDC_LOAD))) load(); }
        else if (rows_[row].open || rows_[row].kind == RowKind::Folder || (rows_[row].kind == RowKind::File && !rows_[row].build.empty())) list_->onOpen(row);
    };
    auto press = [this](int id) { if (IsWindowEnabled(main_.item(id))) command(id, BN_CLICKED); };
    list_->onKey = [press](int key) { if (key == VK_F2) press(IDC_RENAME); if (key == VK_DELETE) press(IDC_DELETE); if (key == VK_F5) press(IDC_REFRESH); };
    temps_->onKey = [press](int key) { if (key == VK_DELETE) press(IDC_DELETE); if (key == VK_F5) press(IDC_REFRESH); };
    list_->onMenu = [this](int row, POINT at) { homeMenu(row, at); };
    temps_->onMenu = [this](int row, POINT at) { tempMenu(row, at); };
}

int Frame::layoutHome(int w, int h) {
    auto& p = home_;
    const int x = 18, wide = w - 36, hint = p.height(IDC_HOME_HINT, wide);
    int y = 12;
    p.put(IDC_HOME_HINT, x, y, wide, hint);
    y += hint + 13;
    int at = p.tab(IDC_IMAGES_TAB, x, y) + 2;
    for (int id : {IDC_ADD_FILE, IDC_ADD_DIR}) p.put(id, at, y + 1, p.width(id), 36), at += p.width(id);
    y += 38;
    p.box(x, y, wide, 52, look::card, kTopRight);
    p.icon(x + 12, y + 17, 18, Icon::Find);
    const int line = p.dip(fontsOf(p.dpi()).height) + 1;
    p.put(IDC_FILTER, x + 50, y + (52 - line) / 2, std::min(300, wide - 70), line);
    y += 52 + 16;
    if (!folders_.empty()) {
        at = p.tab(IDC_TEMPS_TAB, x, y) + 2;
        p.put(IDC_WORK, at, y + 1, std::min(p.width(IDC_WORK), x + wide - at), 36);
        y += 38;
        const int rows = std::min((int)folders_.size(), h < 560 ? 2 : 4), high = temps_->headHeight() + rows * temps_->rowHeight() + 6;
        p.box(x, y, wide, high, look::card, kAllCorners & ~kTopLeft);
        p.put(IDC_TEMPS, x, y + 2, wide - (rows < (int)folders_.size() ? 0 : 2), high - 4);
        y += high + 22;
    }
    p.tab(IDC_LIST_TAB, x, y);
    y += 38;
    if (rows_.empty()) {
        const int text = p.height(IDC_LIST_EMPTY, wide - 40);
        p.box(x, y, wide, text + 68, look::card, kAllCorners & ~kTopLeft);
        p.put(IDC_LIST_EMPTY, x + 20, y + 34, wide - 40, text);
        return y + text + 68 + 12;
    }
    // As high as its rows, up to the end of the page
    const int need = list_->fullHeight() + 8, room = std::max(h - y - 18, list_->headHeight() + 4 * list_->rowHeight()), high = std::min(need, room);
    p.box(x, y, wide, high, look::card, kAllCorners & ~kTopLeft);
    p.put(IDC_LIST, x, y + 3, wide - 1, high - 6);
    return y + high + 12;
}

void Frame::showHome() {
    const auto now = today();
    home_.text(IDC_HOME_HINT, !loaded_ ? L"Add a Windows image, choose the edition, and press Load. Windows 10 from version 2004 and Windows 11 from version 22H2 can be loaded."
                              : loaded_->staging ? L"The temporary WinSxS folder of " + loaded_->edition.name + L" is being made. After that, the menu at the left shows Updates, Apply and Copy."
                                                 : loaded_->edition.name + L" is loaded. Go on with Updates or Apply at the left, or press Unload when you are done with it. You can also load another edition: this one can keep its folder.");
    if (loaded_) {                                        // the row of the edition that is loaded, by the file and its number
        images_.loaded = L"e|" + loaded_->image.path + L"|" + std::to_wstring(loaded_->edition.index);
    }
    else images_.loaded.clear();
    rows_ = homeRows(images_, now);
    std::vector<GridRow> shown;
    for (auto& r : rows_) {
        GridRow g;
        g.text = r.text, g.before = r.before, g.after = r.after;
        g.indent = 12 + (narrow_ ? 8 : 24) * r.level + (r.kind == RowKind::Inside || r.kind == RowKind::Edition ? 17 : 0);
        g.cells = {{r.build}, {r.loaded && !ready() ? L"Loading" : r.status, r.loaded && ready() ? Tone::Good : r.bad ? Tone::Bad : Tone::Mute}, {r.size, Tone::Mute}, {narrow_ ? dayOf(r.date) : r.date, Tone::Mute}};
        if (r.kind == RowKind::Windows || r.kind == RowKind::Version) g.tone = Tone::Mute;
        if (r.kind == RowKind::Folder) g.icon = Icon::Folder, g.open = r.open;
        if (r.kind == RowKind::Inside) g.icon = Icon::Wim;
        if (r.kind == RowKind::Edition) g.tip = r.text;
        if (r.kind == RowKind::File) {
            auto& image = images_.images[r.image];
            g.icon = image.state == ReadState::Ready ? image.file.iso ? Icon::Disc : Icon::Wim : fileOf(image.path).ends_with(L".iso") ? Icon::Disc : Icon::Wim;
            g.open = image.state == ReadState::Ready ? r.open : -1;
            if (r.bad) g.tone = Tone::Mute;
            g.tip = image.path + (image.why.empty() ? L"" : L"\n" + image.why);
        }
        shown.push_back(std::move(g));
    }
    list_->set(std::move(shown));
    auto row = std::ranges::find(rows_, key_, &HomeRow::key);
    if (row == rows_.end() && !key_.empty() && images_.filter.empty()) key_.clear();                           // gone, or in a folder that was closed
    list_->select(row == rows_.end() || key_.empty() ? -1 : (int)(row - rows_.begin()));
    home_.text(IDC_LIST_EMPTY, images_.images.empty() ? L"No images yet. Press File for one image, or Directory for every image in a folder and its subfolders." : L"Nothing fits this filter.");

    shown.clear();
    for (auto& t : folders_) {
        const bool own = loaded_ && same(t.path, loaded_->place), comes = own && loaded_->staging, goes = dropping_ && same(t.path, dropping_->path);
        const int days = daysOld(t);
        GridRow g{t.name};
        g.icon = Icon::Folder;
        g.tip = t.path;
        const bool old = !own && choices_.keepDays && days >= choices_.keepDays;
        g.cells = {{t.build}, {own && !loaded_->temp.empty() ? L"Loaded" : tempStatus(t, choices_.keepDays, days, now), old ? Tone::Warn : own && !loaded_->temp.empty() ? Tone::Good : Tone::Ink}, {comes ? L"" : mbText(t.bytes), Tone::Mute}, {narrow_ ? dayOf(whenText(t.used, now)) : whenText(t.used, now), Tone::Mute}};
        if (comes || goes) {
            const double part = goes ? dropping_->part : loaded_->part;
            g.cells[1] = {goes || loaded_->deleting ? L"Deleting" : L"Staging", Tone::Ink, Mark::None, (int)(part * 1000), std::to_wstring((int)(part * 100)) + L" %"};
        }
        shown.push_back(std::move(g));
    }
    temps_->set(std::move(shown));
    auto temp = std::ranges::find_if(folders_, [&](auto& t) { return same(t.path, temp_); });
    if (temp == folders_.end()) temp_.clear();
    temps_->select(temp_.empty() ? -1 : (int)(temp - folders_.begin()));
    home_.face(IDC_WORK, Icon::Right, choices_.work);
    home_.arrange();
    showFrame();
}

const HomeRow* Frame::selectedRow() const { auto r = std::ranges::find(rows_, key_, &HomeRow::key); return key_.empty() || r == rows_.end() ? nullptr : &*r; }
const TempFolder* Frame::selectedTemp() const { auto t = std::ranges::find(folders_, temp_, &TempFolder::path); return temp_.empty() || t == folders_.end() ? nullptr : &*t; }

// ---------------------------------------------------------------- The list of images

void Frame::saveImages() {
    if (listLost_) return;
    try { saveList(L"images.txt", imagesText(images_.images)); }
    catch (const std::exception& e) { log(L"The list of images cannot be saved: " + wide(e.what())); }
}

void Frame::addFiles() {
    dialog([this] {
        auto files = pickFiles(window_, L"Windows images to add", L"Windows images (*.iso, *.wim, *.esd, *.swm)", L"*.iso;*.wim;*.esd;*.swm", true);
        if (files.empty()) return;
        readImages(addImages(images_, L"", files));
        saveImages();
        if (key_.empty() && temp_.empty()) key_ = L"f|" + files[0];
        show();
    });
}

void Frame::addDirectory() {
    dialog([this] {
        auto dir = pickFolder(window_, L"Folder with Windows images", L"");
        if (dir.empty()) return;
        auto files = std::make_shared<std::vector<std::wstring>>();
        reading_++;
        post(Light, [dir, files](Progress& p) { *files = imagesUnder(dir, p); }, [this, dir, files](std::exception_ptr e) {
            reading_--;
            if (wasCancelled(e)) return;
            if (e) return tell(L"The folder cannot be read.", errorOf(e));
            if (files->empty()) return tell(L"There are no image files in this folder or its subfolders.", dir);
            readImages(addImages(images_, dir, *files));
            saveImages();
        });
    });
}

void Frame::readImages(const std::vector<std::wstring>& paths) {
    for (auto& path : paths) {
        auto it = std::ranges::find_if(images_.images, [&](auto& i) { return same(i.path, path); });
        if (it == images_.images.end()) continue;
        it->state = ReadState::Waiting;
        reading_++;
        auto row = std::make_shared<ImageRow>(*it);
        post(Light, [row](Progress& p) { *row = readRow(*row, p); }, [this, row](std::exception_ptr e) {
            reading_--;
            if (wasCancelled(e)) return;
            if (e) row->state = ReadState::Failed, row->why = errorOf(e);
            imageRead(*row);
        });
    }
}

void Frame::imageRead(const ImageRow& row) {
    auto it = std::ranges::find_if(images_.images, [&](auto& i) { return same(i.path, row.path); });
    if (it != images_.images.end()) {                     // else it was forgotten meanwhile
        it->state = row.state, it->why = row.why, it->file = row.file;
        if (!row.why.empty()) log(row.path + L": " + row.why);
        const bool added = std::exchange(it->fresh, false);
        if (added && row.state == ReadState::Foreign) {
            foreign_.push_back({row.path, row.why});
            images_.images.erase(it);
            saveImages();
        }
    }
    if (reading_ || foreign_.empty()) return;
    auto all = std::exchange(foreign_, {});               // one message for all that were added together
    std::vector<std::wstring> lines;
    for (auto& f : all) lines.push_back(all.size() == 1 ? f.file : f.file + L": " + f.why);
    Say say{L"Not a Windows image", all.size() == 1 ? L"There is no Windows installation in this file, so it was not added. " + all[0].why : L"There is no Windows installation in these files, so they were not added.", L"", joined(lines)};
    dialog([this, say] { forge::show(window_, say); });
}

void Frame::refresh() {
    std::vector<std::wstring> all;
    for (auto& i : images_.images) if (i.state != ReadState::Waiting && !(busy_ != Busy::None && loaded_ && same(i.path, loaded_->image.path))) all.push_back(i.path);
    readImages(all);
    refreshTemps();
    show();
}

void Frame::refreshTemps() {
    auto found = std::make_shared<std::vector<TempFolder>>();
    post(Light, [found, work = choices_.work](Progress&) { *found = tempFolders(work); }, [this, found, work = choices_.work](std::exception_ptr e) {
        if (work != choices_.work || wasCancelled(e)) return;
        if (e) log(L"The temporary folders cannot be read: " + errorOf(e));
        folders_ = std::move(*found);
        withPlace();
    });
}

void Frame::withPlace() {
    if (!loaded_ || !loaded_->staging || loaded_->work != choices_.work || std::ranges::any_of(folders_, [&](auto& t) { return same(t.path, loaded_->place); })) return;
    folders_.insert(folders_.begin(), {loaded_->place, fileOf(loaded_->place), buildOf(loaded_->edition), loaded_->image.path});
}

// ---------------------------------------------------------------- Load

void Frame::load() {
    auto row = selectedRow();
    if (!row || busy_ != Busy::None || dropping_ || looking_ || row->loaded || !actionsOf(images_, row).load) return;
    auto& file = images_.images[row->image].file;
    look(file, file.editions[row->edition], L"");
}

void Frame::look(const ImageFile& file, const Edition& edition, const std::wstring& but) {
    auto plan = std::make_shared<StagePlan>();
    planning_ = true, looking_++;                         // the image has to be read to know which folder it gets
    post(Light, [this, plan, file, edition, but, work = choices_.work, downloads = choices_.downloads](Progress& p) {
        guard({work, downloads}, p);
        *plan = planStage(work, file, edition, p, {L"", but});
    }, [this, plan, file, edition, but, work = choices_.work](std::exception_ptr e) {
        planning_ = false, looking_--;
        show();
        if (wasCancelled(e)) return;
        if (e) return tell(L"The edition was not loaded.", errorOf(e));
        dialog([this, plan, file, edition, but, work] {
            auto can = [&] { return busy_ == Busy::None && !dropping_ && !looking_ && !closing_ && same(work, choices_.work); };
            if (!can()) return;
            const auto place = loaded_ ? loaded_->place : L"";
            if (!but.empty() && !same(place, but)) return;                      // it was unloaded meanwhile, and the user can have chosen to keep it
            const bool there = loaded_ && (!loaded_->temp.empty() || std::ranges::any_of(folders_, [&](auto& t) { return same(t.path, place); }));
            const auto question = but.empty() ? loadQuestion(*plan, edition, there ? &loaded_->edition : nullptr, place, there && !loaded_->temp.empty()) : std::nullopt;
            if (!question) return stage(file, edition, *plan, but);
            Say say{L"Load", question->main, question->more, question->choose ? place : plan->place, question->warn ? Icon::Warning : Icon::Load, {{IDYES, L"Load"}, {IDNO, L"Cancel"}}, IDYES};
            if (question->choose) say.buttons = {{IDYES, question->keep ? L"Keep it, then load (recommended)" : L"Keep it, then load"}, {IDIGNORE, question->keep ? L"Delete it, then load" : L"Delete it, then load (recommended)"}, {IDNO, L"Cancel"}}, say.main = question->keep ? IDYES : IDIGNORE;
            const int pressed = forge::show(window_, say);
            if (!can() || (loaded_ ? loaded_->place : L"") != place) return;                 // changed while the question was there
            if (pressed == IDYES) stage(file, edition, *plan, L"");
            if (pressed == IDIGNORE) look(file, edition, place);                            // the new one can get the name of the one that goes
        });
    });
    show();
}

void Frame::stage(const ImageFile& image, const Edition& edition, const StagePlan& plan, const std::wstring& but) {
    const auto last = loaded_;
    remember();
    changedOrder();
    loaded_ = Loaded{image, edition, folderOf(plan.place), plan.place};
    loaded_->number = ++loads_;
    loaded_->staging = true;
    loaded_->store = wide(plan.store);
    if (last) loaded_->oldPlace = last->place, loaded_->oldImage = last->image.path;
    const auto list = lists_.find(loaded_->store);
    added_ = list == lists_.end() ? std::vector<UpdateRow>() : list->second.list;
    update_ = -1;
    withPlace();
    busy_ = Busy::Stage;
    log(L"Loading " + edition.name + L" of " + image.path);
    auto result = std::make_shared<Staged>();
    post(Heavy, [this, result, file = image, edition, but, work = loaded_->work, number = loads_](Progress& p) {
        auto details = std::make_shared<ImageDetails>(detailsOf(file, edition, p));
        workers_[Heavy]->inWindow([this, details, number] {
            if (closing_ || !loaded_ || loaded_->number != number) return;
            loaded_->details = *details;
            if (!details->version.empty()) loaded_->edition.version = details->version;
            loaded_->begun = true;
            if (auto out = takeOutInstalled(added_, *details, familyOf(loaded_->edition.build)); !out.empty()) {
                update_ = -1;
                changedOrder();
                tellMessages(messagesOf({std::move(out)}));
            }
            show();
        });
        *result = runStage(work, file, edition, p, {L"", but});
    }, [this, result, gone = last && !but.empty() ? last->store : L""](std::exception_ptr e) {
        if (!e && gone != loaded_->store) lists_.erase(gone);                       // its folder was deleted
        staged(e, *result);
    });
    page_ = Page::Home;
    show();
}

void Frame::staged(std::exception_ptr e, const Staged& result) {
    busy_ = Busy::None;
    const bool stopped = std::exchange(stopping_, false);
    if (!e && !stopped) {
        loaded_->staging = false;
        loaded_->temp = loaded_->place = result.path;
        // The updates that are in the folder go on the list. What is not on it then counts as added later, not as taken off
        // If this folder was loaded before, the list is the one from then: what was taken off it stays off, and Process makes the folder anew
        const auto before = lists_.find(loaded_->store);
        auto gone = result.gone;
        loaded_->in = updatesInFolder(added_, before == lists_.end() ? nullptr : &before->second, result.in, gone, loaded_->details ? &*loaded_->details : nullptr, familyOf(loaded_->edition.build));
        loaded_->checkpoint = std::ranges::any_of(result.in, [](auto& u) { return u.info.kb == kCheckpointKb; }) || std::ranges::any_of(result.gone, [](auto& u) { return u.kb == kCheckpointKb; });
        if (!gone.empty()) {
            std::wstring names;
            for (auto& u : gone) names += (names.empty() ? L"" : L"\n") + u.kb + L"  " + u.file;
            tell(L"These updates are in the temporary folder, but their files are gone or cannot be read. They stay in it, and are not on the list.", names, true);
        }
        std::wstring lost;
        for (auto& u : result.lost) if (std::ranges::none_of(added_, [&](auto& a) { return NoCaseEqual()(a.info.file, u.file) || (!u.kb.empty() && a.info.kb == u.kb); })) lost += (lost.empty() ? L"" : L"\n") + u.kb + L"  " + u.file;
        if (!lost.empty()) tell(L"The temporary folder was not complete, so it was made anew. These updates were in it and are not any more. Add them again on Updates if the WIM needs them.", lost, true);
        loaded_->bytes = result.bytes;
        status_ = result.reused ? L"Loaded. Its folder was there already and is used on, with the updates in it" : L"Loaded";
        if (!theirs_.empty()) status_ = L"Loaded. Another user of this PC may still change files in the program's folders. The log says where";
        refreshTemps();
        return askSpace();
    }
    drop();
    status_ = !e ? L"Not loaded. The temporary folder was complete already, and stays" : L"Not loaded";                // no error: the Cancel came when it was just done, or a folder from before was used
    if (!e) return;
    if (!wasCancelled(e)) tell(L"The edition was not loaded.", errorOf(e));
}

void Frame::unload() {
    if (!loaded_ || dropping_ || planning_) return;
    if (busy_ == Busy::Stage) return stop(Busy::Stage);
    if (busy_ != Busy::None) return;
    dialog([this, number = loaded_->number] {
        const auto place = loaded_->place;
        const bool made = std::ranges::any_of(folders_, [&](auto& t) { return same(t.path, place) && t.wimMade; });
        const Say say{L"Unload", L"Unload " + loaded_->edition.name + L" " + buildOf(loaded_->edition) + L"?", made ? L"A WIM was made from its temporary WinSxS folder, so the folder is not needed any more. Keep it if you want to add more updates later. The WIM stays in both cases." : L"No WIM was made from its temporary WinSxS folder as it is now. If you delete the folder, it must be made again, and the updates added again.", place, Icon::Bin,
                      {{IDYES, made ? L"Delete the folder (recommended)" : L"Delete the folder"}, {IDIGNORE, made ? L"Keep the folder" : L"Keep the folder (recommended)"}, {IDNO, L"Cancel"}}, made ? IDYES : IDIGNORE};
        const int pressed = forge::show(window_, say);
        if ((pressed != IDYES && pressed != IDIGNORE) || !loaded_ || loaded_->number != number || busy_ != Busy::None || dropping_ || closing_) return;
        const bool there = !loaded_->temp.empty() || std::ranges::any_of(folders_, [&](auto& t) { return same(t.path, place); });
        drop();
        if (pressed == IDYES && there) dropFolder(place);
    });
}

void Frame::dropFolder(const std::wstring& path) {
    dropping_ = Dropping{path};
    for (auto& t : folders_) if (same(t.path, path)) lists_.erase(t.store);
    log(L"Deleting " + path);
    post(Light, [path](Progress& p) { if (present(path)) dropTemp(folderOf(path), path, p); }, [this, path](std::exception_ptr e) {
        dropping_.reset();
        if (!e) std::erase_if(folders_, [&](auto& t) { return same(t.path, path); });
        refreshTemps();
        if (e && !wasCancelled(e)) tell(L"The folder was not deleted completely.", errorOf(e));
    });
    show();
}

void Frame::remember() { if (loaded_ && !loaded_->staging) lists_[loaded_->store] = {added_, loaded_->in}; }           // while it stages, the list does not have what is in the folder

void Frame::drop() {
    remember();
    loaded_.reset();
    added_.clear();
    update_ = -1;
    run_.reset();
    result_.reset();
    copied_.clear();
    status_ = L"Ready";
    page_ = Page::Home;
    refreshTemps();
    show();
}

// ---------------------------------------------------------------- Rename, Forget, Delete

void Frame::rename() {
    auto row = selectedRow();
    if (!row || !actionsOf(images_, row).rename) return;
    const auto image = images_.images[row->image];
    list_->rename((int)(row - rows_.data()), fileOf(image.path), [this, image](const std::wstring& name) {
        if (name == fileOf(image.path)) return;
        if (auto why = renameProblem(image, name); !why.empty()) return tell(L"The file keeps its name.", why);
        const auto to = renamed(image.path, name);
        post(Light, [from = image.path, to](Progress&) { renameImage(from, to); }, [this, from = image.path, to](std::exception_ptr e) {
            if (wasCancelled(e)) return;
            if (e) return tell(L"The file keeps its name.", errorOf(e));
            for (auto& i : images_.images) if (same(i.path, from)) i.path = i.file.path = to;
            if (loaded_ && same(loaded_->image.path, from)) loaded_->image.path = to;
            key_ = L"f|" + to;
            saveImages();
        });
    });
}

void Frame::forget() {
    auto row = selectedRow();
    if (!row) return;
    std::vector<std::wstring> paths;
    for (auto i : imagesOf(images_, *row)) paths.push_back(images_.images[i].path);
    if (paths.empty()) return;
    dialog([this, paths] {
        Say say{L"Forget", (paths.size() > 1 ? L"Take these " + std::to_wstring(paths.size()) + L" images off the list? The files stay" : L"Take this image off the list? The file stays") + L" on the disk.", L"", joined(paths), Icon::Forget, {{IDYES, L"Yes"}, {IDNO, L"No"}}, IDNO};
        if (forge::show(window_, say) != IDYES) return;
        std::erase_if(images_.images, [&](auto& i) { return std::ranges::any_of(paths, [&](auto& p) { return same(p, i.path); }); });
        key_.clear();
        saveImages();
        show();
    });
}

void Frame::remove() {
    if (auto t = selectedTemp()) return dialog([this, path = t->path] {
        if (dropping_) return;
        const Say say{L"Delete", L"Delete this temporary WinSxS folder? A WIM made from it stays. The folder does not go to the Recycle Bin, but it can be made again.", L"", path, Icon::Warning, {{IDYES, L"Yes"}, {IDNO, L"No"}}, IDNO};
        if (forge::show(window_, say) != IDYES || dropping_) return;
        if (inUse(path)) return showText(window_, L"This folder is in use now.", path, false);
        if (loaded_ && same(loaded_->place, path)) {
            drop();
        }
        dropFolder(path);
    });
    auto row = selectedRow();
    if (!row || !actionsOf(images_, row).remove) return;
    dialog([this, path = images_.images[row->image].path] {
        const Say say{L"Delete", L"Move this file to the Recycle Bin? It is taken off the list too.", L"", path, Icon::Warning, {{IDYES, L"Yes"}, {IDNO, L"No"}}, IDNO};
        if (forge::show(window_, say) != IDYES) return;
        post(Light, [window = window_, path](Progress&) { toRecycleBin(window, path); }, [this, path](std::exception_ptr e) {
            if (wasCancelled(e)) return;
            if (e) return tell(L"The file was not deleted.", errorOf(e));
            std::erase_if(images_.images, [&](auto& i) { return same(i.path, path); });
            key_.clear();
            saveImages();
        });
    });
}

// ---------------------------------------------------------------- Menus of the right mouse button

void Frame::homeMenu(int row, POINT at) {
    int chosen = 0;
    switch (rows_[row].kind) {
    case RowKind::Edition: chosen = !rows_[row].loaded ? menu(at, {{IDC_LOAD, {Icon::Load, L"Load"}}}) : menu(at, {{IDC_UNLOAD, {ready() ? Icon::Refresh : Icon::Close, ready() ? L"Unload" : L"Cancel"}}}); break;
    case RowKind::Place: chosen = menu(at, {{IDC_WHERE, {Icon::Folder, L"Explore directory"}}}); break;
    case RowKind::Folder: chosen = menu(at, {{IDC_WHERE, {Icon::Folder, L"Explore directory"}}, {0, {}}, {IDC_FORGET, {Icon::Forget, L"Forget"}}}); break;
    case RowKind::File: chosen = menu(at, {{IDC_RENAME, {Icon::Rename, L"Rename\tF2"}}, {IDC_WHERE, {Icon::Folder, L"Open file location"}}, {0, {}}, {IDC_FORGET, {Icon::Forget, L"Forget"}}, {IDC_DELETE, {Icon::Bin, L"Delete\tDel"}}}); break;
    default: return;
    }
    if (chosen) command(chosen, BN_CLICKED);
}

void Frame::tempMenu(int row, POINT at) {
    const bool own = loaded_ && same(folders_[row].path, loaded_->place);
    if (int chosen = own ? menu(at, {{IDC_UNLOAD, {ready() ? Icon::Refresh : Icon::Close, ready() ? L"Unload" : L"Cancel"}}, {0, {}}, {IDC_WHERE, {Icon::Folder, L"Explore directory"}}, {0, {}}, {IDC_DELETE, {Icon::Bin, L"Delete\tDel"}}}) : menu(at, {{IDC_WHERE, {Icon::Folder, L"Explore directory"}}, {0, {}}, {IDC_DELETE, {Icon::Bin, L"Delete\tDel"}}})) command(chosen, BN_CLICKED);
}

}
