// WinSxSForge.exe: puts Windows images, updates and a build in a row that ends with a WIM that DISM can repair Windows from.
// Here: the window with its menu, and how work and dialogs take turns. The pages are in frame_*.cpp
#include "frame.h"
#include "diag.h"
#include "dialogs.h"
#include "folder.h"
#include "resource.h"
#include "version.h"
#include <dwmapi.h>
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <new>
#include <utility>

namespace forge {

namespace {

constexpr int kTitle = 44, kFoot = 32, kCaptionButton = 46, kLeastWidth = 640, kLeastHeight = 700;

// For each settings folder one window: two would write over each other's list of images. The window has it as a property, the program as a mutex
std::wstring instanceName() {
    auto dir = settingsDir();
    std::ranges::transform(dir, dir.begin(), towlower);
    const auto text = utf8(dir);
    return L"Local\\WinSxSForge." + wide(sha256({(const uint8_t*)text.data(), text.size()}));
}

int frameHeight(HWND w) { const UINT dpi = GetDpiForWindow(w); return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi); }

}

// Brings the window that is there already to the front. False: there is none. The mutex stays open until the program ends
bool isSecondStart() {
    const auto name = instanceName();
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!mutex && GetLastError() != ERROR_ACCESS_DENIED) return false;         // denied: it is there, and was started as administrator
    for (const auto end = GetTickCount64() + 10000; GetTickCount64() < end; Sleep(100)) {
        if (const auto got = mutex ? WaitForSingleObject(mutex, 0) : WAIT_TIMEOUT; got == WAIT_OBJECT_0 || got == WAIT_ABANDONED) return false;
        // None of these calls waits for the other program, which may hang
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"WinSxSForge", nullptr)) != nullptr;) if (GetPropW(w, name.c_str())) {
            if (IsIconic(w)) ShowWindowAsync(w, SW_RESTORE);
            SetForegroundWindow(GetLastActivePopup(w));
            return true;
        }
    }
    MessageBoxW(nullptr, L"WinSxSForge is still starting or closing. Wait a moment, then start it again.", L"WinSxSForge", MB_ICONINFORMATION | MB_SETFOREGROUND);
    return true;
}

std::wstring errorOf(std::exception_ptr e) {
    try { std::rethrow_exception(e); }
    catch (const std::bad_alloc&) { return L"There is not enough memory."; }
    catch (const std::exception& x) { return wide(x.what()); }
    catch (const Cancelled&) { return L""; }
    catch (...) { return L"Unknown error."; }
}

bool wasCancelled(std::exception_ptr e) {
    try { if (e) std::rethrow_exception(e); }
    catch (const Cancelled&) { return true; }
    catch (...) {}
    return false;
}

Frame::Frame(int show) {
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    readTheme();
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = procedure;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(IDI_APP));
    c.lpszClassName = L"WinSxSForge";
    RegisterClassExW(&c);
    CreateWindowExW(WS_EX_APPWINDOW | WS_EX_CONTROLPARENT, c.lpszClassName, L"WinSxSForge", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 0, 0, nullptr, nullptr, c.hInstance, this);
    if (!window_ || !workers_[Net]) { window_ = nullptr; return; }
    ShowWindow(window_, show);
    SendMessageW(window_, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS | UISF_HIDEACCEL), 0);       // until a key is used to go around
    UpdateWindow(window_);
    SetFocus(main_.item(IDC_NAV_HOME));
    SetPropW(window_, instanceName().c_str(), window_);   // from now on a second start finds it
}

Frame::~Frame() { for (auto& w : workers_) w.reset(); }

int Frame::run() {
    if (!window_) return 1;
    MSG m;
    HWND focus = nullptr;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window_, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (auto now = GetFocus(); now != std::exchange(focus, now) && now) for (auto p : {&home_, &updates_, &apply_, &copy_}) if (GetKeyState(VK_LBUTTON) >= 0) p->reveal(now);
    }
    return 0;
}

LRESULT CALLBACK Frame::procedure(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto self = (Frame*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
        self->window_ = window;
    }
    auto self = (Frame*)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!self) return DefWindowProcW(window, m, w, l);
    try { return self->handle(m, w, l); }
    catch (...) {                                         // none may get into Windows' code
        MessageBoxW(window, L"Something went wrong in this window, maybe because there is not enough memory. Close other programs and try again.", L"WinSxSForge", MB_ICONWARNING);
        return 0;
    }
}

LRESULT Frame::handle(UINT m, WPARAM w, LPARAM l) {
    LRESULT result = 0;
    if (main_.window() && main_.handle(m, w, l, result)) return result;
    switch (m) {
    case WM_CREATE: created(); return 0;
    // The window has no caption of Windows: its place belongs to the page. The frame at the other sides stays, and with it the shadow and the round corners
    case WM_NCCALCSIZE: {
        if (!w) break;
        auto& r = ((NCCALCSIZE_PARAMS*)l)->rgrc[0];
        const auto top = r.top;
        result = DefWindowProcW(window_, m, w, l);
        r.top = top + (IsZoomed(window_) ? frameHeight(window_) : 0);
        return result;
    }
    case WM_NCHITTEST: return hitTest({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
    case WM_ACTIVATE:                                     // back from a dialog or another program, the keyboard is where it was
        if (LOWORD(w) == WA_INACTIVE) focus_ = GetFocus();
        else if (!HIWORD(w) && focus_ && IsChild(window_, focus_) && IsWindowEnabled(focus_) && IsWindowVisible(focus_)) { SetFocus(focus_); return 0; }
        break;
    case WM_NCACTIVATE: return DefWindowProcW(window_, m, w, -1);                                       // paints no caption
    case WM_NCMOUSEMOVE:
    case WM_NCMOUSELEAVE:
    case WM_MOUSEMOVE: {
        const int now = m == WM_NCMOUSEMOVE && (w == HTMINBUTTON || w == HTMAXBUTTON || w == HTCLOSE) ? (int)w : 0;
        if (std::exchange(hot_, now) != now) {
            if (!now) pressed_ = 0;
            RECT r = captionButton(HTMINBUTTON), last = captionButton(HTCLOSE);
            r.right = last.right;
            InvalidateRect(window_, &r, FALSE);
        }
        if (m == WM_NCMOUSEMOVE) {
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, window_};
            TrackMouseEvent(&t);
        }
        break;
    }
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (w != HTMINBUTTON && w != HTMAXBUTTON && w != HTCLOSE) break;
        pressed_ = (int)w;
        return 0;                                         // else Windows would paint its own button there
    case WM_NCLBUTTONUP:
        if (w != HTMINBUTTON && w != HTMAXBUTTON && w != HTCLOSE) break;
        if (std::exchange(pressed_, 0) == (int)w) PostMessageW(window_, WM_SYSCOMMAND, w == HTCLOSE ? SC_CLOSE : w == HTMINBUTTON ? SC_MINIMIZE : IsZoomed(window_) ? SC_RESTORE : SC_MAXIMIZE, 0);
        return 0;
    case WM_NCRBUTTONUP:
        if (w != HTCAPTION) break;
        systemMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        return 0;
    case WM_GETMINMAXINFO: {
        MONITORINFO screen{sizeof screen};
        GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &screen);
        const UINT dpi = GetDpiForWindow(window_);
        auto& area = screen.rcWork;
        ((MINMAXINFO*)l)->ptMinTrackSize = {std::min<LONG>(MulDiv(kLeastWidth, dpi, 96), area.right - area.left), std::min<LONG>(MulDiv(kLeastHeight, dpi, 96), area.bottom - area.top)};
        return 0;
    }
    case WM_DPICHANGED: {
        auto& r = *(const RECT*)l;
        for (auto p : {&main_, &home_, &updates_, &apply_, &copy_}) p->setDpi(LOWORD(w));
        SetWindowPos(window_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE: {
        const auto before = std::pair(look::back, look::ink);
        readTheme();
        if (before == std::pair(look::back, look::ink)) return 0;
        darken(window_);
        for (auto p : {&main_, &home_, &updates_, &apply_, &copy_}) p->recolor();
        return 0;
    }
    case WM_DEVICECHANGE: if (page_ == Page::Copy && workers_[Light]) refreshDrives(); return TRUE;
    case WM_COMMAND: if (!showing_) command(LOWORD(w), HIWORD(w)); return 0;
    case WM_TIMER: showNews(); return 0;
    case WM_CLOSE: close(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case kNarrow: showHome(); return 0;
    case kAi: aiNews(); return 0;
    case Worker::kDone: Worker::done(l); return 0;
    case Worker::kCall: Worker::call(l); return 0;
    case Worker::kAsk: question(l); return 0;
    }
    return DefWindowProcW(window_, m, w, l);
}

void Frame::created() {
    darken(window_);
    main_.use(window_, &look::side);
    main_.button(IDC_MENU, Kind::Flat, Icon::Menu, L"Menu", L"Menu");
    main_.label(IDC_TITLE, L"WinSxSForge", {Tone::Ink, Font::Title});
    main_.button(IDC_NAV_HOME, Kind::Nav, Icon::Home, L"Home", L"Home");
    main_.label(IDC_NAV_INTEGRATE, L"Integrate", {Tone::Mute, Font::Small});
    main_.button(IDC_NAV_UPDATES, Kind::Nav, Icon::Updates, L"Updates", L"Updates");
    main_.label(IDC_NAV_FINISH, L"Finish", {Tone::Mute, Font::Small});
    main_.button(IDC_NAV_APPLY, Kind::Nav, Icon::Go, L"Apply", L"Apply");
    main_.button(IDC_NAV_COPY, Kind::Nav, Icon::Copy, L"Copy", L"Copy");
    main_.button(IDC_SLIM, Kind::Flat, Icon::Side, L"Small menu", L"Small menu");

    main_.button(IDC_LOAD, Kind::Flat, Icon::Load, L"Load");
    main_.button(IDC_RENAME, Kind::Flat, Icon::Rename, L"Rename");
    main_.button(IDC_WHERE, Kind::Flat, Icon::Folder, L"Open file location", L"Open file location");
    main_.button(IDC_EXPAND, Kind::Flat, Icon::Expand, L"Expand all", L"Expand all");
    main_.button(IDC_COLLAPSE, Kind::Flat, Icon::Collapse, L"Collapse all", L"Collapse all");
    main_.button(IDC_REFRESH, Kind::Flat, Icon::Refresh, L"Refresh");
    main_.button(IDC_FORGET, Kind::Flat, Icon::Forget, L"Forget");
    main_.button(IDC_DELETE, Kind::Flat, Icon::Bin, L"Delete");
    main_.button(IDC_UP_WHERE, Kind::Flat, Icon::Folder, L"Open file location");
    main_.button(IDC_UP_OFF, Kind::Flat, Icon::Forget, L"Take off the list");
    main_.button(IDC_UP_RESET, Kind::Flat, Icon::Refresh, L"Reset");
    main_.button(IDC_PROCESS, Kind::Flat, Icon::Go, L"Process");
    main_.button(IDC_STOP, Kind::Flat, Icon::Close, L"Cancel");
    main_.button(IDC_UNLOAD, Kind::Flat, Icon::Refresh, L"Unload");
    main_.button(IDC_COPY_BAR, Kind::Flat, Icon::Copy, L"Copy");
    main_.button(IDC_COPY_STOP, Kind::Flat, Icon::Close, L"Cancel");
    for (auto p : {&home_, &updates_, &apply_, &copy_}) p->child(window_);     // after the bar in the order of the Tab key
    main_.label(IDC_STATUS, L"", {Tone::Ink, Font::Small});
    main_.label(IDC_AI, L"", {Tone::Warn, Font::Small});
    main_.label(IDC_EDITION, L"", {Tone::Ink, Font::Small, false, DT_RIGHT});
    main_.layout = [this](int w, int h) { return layoutFrame(w, h); };
    main_.paintMore = [this](HDC dc) { paintCaption(dc); };

    choices_ = loadChoices();
    makeHome();
    makeUpdates();
    makeApply();
    makeCopy();
    for (auto& w : workers_) w = std::make_unique<Worker>(window_);
    workers_[Heavy]->debug(systemText());
    setProxy(choices_.proxy);

    MONITORINFO screen{sizeof screen};
    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTOPRIMARY), &screen);
    auto& area = screen.rcWork;
    const int width = std::min<int>(main_.px(1280), area.right - area.left), high = std::min<int>(main_.px(820), area.bottom - area.top);
    SetWindowPos(window_, nullptr, area.left + (area.right - area.left - width) / 2, area.top + (area.bottom - area.top - high) / 2, width, high, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    show();
    refreshTemps();
    try {
        images_.images = imagesFrom(loadList(L"images.txt"));
        std::vector<std::wstring> all;
        for (auto& i : images_.images) all.push_back(i.path);
        readImages(all);
    }
    catch (const std::exception& e) {
        listLost_ = true;
        post(Light, [](Progress&) {}, [this, why = wide(e.what())](std::exception_ptr) { tell(L"The list of images cannot be read.", why + L"\n\nIt stays as it is. Images that you add now are not remembered. Close the program, and start it again when the file can be read."); });     // when the window is there
    }
    show();
}

// ---------------------------------------------------------------- The frame around the pages

int Frame::layoutFrame(int w, int h) {
    auto& p = main_;
    const bool slim = slim_ || w < 900;
    const int side = slim ? 58 : 232, end = h - kFoot;
    if (const bool now = w - side < 760; std::exchange(narrow_, now) != now) PostMessageW(window_, kNarrow, 0, 0);          // not from in here
    // The bar first: in a narrow window it goes on in a second row, and the page begins below it
    int x = side + 12, y = kTitle + 10;
    bool gap = false;
    auto button = [&](int id) {
        const int need = p.width(id);
        if (x > side + 12 && x + (gap ? 15 : 0) + need > w - 8) x = side + 12, y += 38;
        else if (gap) p.box(x + 6, y + 5, 1, 26, look::line, look::line, 0), x += 15;
        gap = false;
        p.put(id, x, y, need, 36);
        x += need + 2;
    };
    auto line = [&] { gap = true; };
    switch (page_) {
    case Page::Home:
        button(IDC_LOAD), line();
        for (int id : {IDC_RENAME, IDC_WHERE, IDC_EXPAND, IDC_COLLAPSE, IDC_REFRESH}) button(id);
        line(), button(IDC_FORGET), button(IDC_DELETE);
        break;
    case Page::Updates:
        button(IDC_UP_WHERE), button(IDC_UP_OFF), line(), button(IDC_UP_RESET);
        break;
    case Page::Apply:
        if (busy_ == Busy::Build) button(IDC_STOP);
        else button(IDC_PROCESS), line(), button(IDC_UNLOAD);
        break;
    case Page::Copy: button(busy_ == Busy::Copy ? IDC_COPY_STOP : IDC_COPY_BAR);
    }
    const int top = y + 46;
    p.box(0, 0, w + 2, kTitle, look::bar, look::bar, 0);
    p.box(side, top, w + 2 - side, end - top, look::back, look::back, 0);
    p.box(0, end, w + 2, kFoot + 2, look::bar, look::bar, 0);
    if (!dark()) p.box(side, top - 1, w + 2 - side, 1, look::line, look::line, 0), p.box(side - 1, kTitle, 1, end - kTitle, look::line, look::line, 0), p.box(0, kTitle - 1, w + 2, 1, look::line, look::line, 0), p.box(0, end, w + 2, 1, look::line, look::line, 0);
    p.put(IDC_MENU, 8, 4, 42, 36);
    p.icon(slim ? 14 : 16, 60, 30, Icon::Logo);
    if (!slim) p.put(IDC_TITLE, 56, 60, side - 64, 30);
    const int wide = side - 16;
    p.put(IDC_NAV_HOME, 8, 110, wide, 38);
    if (ready()) {
        if (!slim) p.put(IDC_NAV_INTEGRATE, 18, 164, wide - 10, 19), p.put(IDC_NAV_FINISH, 18, 243, wide - 10, 19);
        const int apply = slim ? 190 : 268;
        p.put(IDC_NAV_UPDATES, 8, slim ? 150 : 189, wide, 38);
        p.put(IDC_NAV_APPLY, 8, apply, wide, 38);
        p.put(IDC_NAV_COPY, 8, apply + 40, wide, 38);
    }
    if (w >= 900) p.put(IDC_SLIM, 8, end - 50, 42, 38);

    const int right = std::min(p.width(IDC_EDITION) + 4, w / 2);
    const int ai = ai_ ? p.width(IDC_AI) + 4 : 0;
    if (ai) p.put(IDC_AI, w - 32 - right - ai, end + 5, ai, 22);
    p.put(IDC_STATUS, 16, end + 5, w - 48 - right - (ai ? ai + 16 : 0), 22);
    p.put(IDC_EDITION, w - 16 - right, end + 5, right, 22);

    RECT area;
    GetClientRect(window_, &area);
    Panel* pages[] = {&home_, &updates_, &apply_, &copy_};
    for (auto page : pages) {
        const bool seen = page == pages[(int)page_];
        if (seen) SetWindowPos(page->window(), nullptr, p.px(side), p.px(top), area.right - p.px(side), p.px(end) - p.px(top), SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(page->window(), seen ? SW_SHOWNA : SW_HIDE);
    }
    return h;
}

RECT Frame::captionButton(int hit) const {
    RECT r;
    GetClientRect(window_, &r);
    const int wide = main_.px(kCaptionButton), place = hit == HTCLOSE ? 1 : hit == HTMAXBUTTON ? 2 : 3;
    r.left = r.right - place * wide;
    r.right = r.left + wide;
    r.bottom = main_.px(kTitle);
    return r;
}

void Frame::paintCaption(HDC dc) {
    for (auto [hit, icon] : {std::pair{HTMINBUTTON, Icon::Minimize}, {HTMAXBUTTON, IsZoomed(window_) ? Icon::Restore : Icon::Maximize}, {HTCLOSE, Icon::Quit}}) {
        RECT r = captionButton(hit);
        const bool hot = hot_ == hit;
        if (hot) FillRect(dc, &r, brushOf(!dark() ? look::hot : hit == HTCLOSE ? RGB(196, 43, 28) : pressed_ == hit ? look::rowHot : look::hot));
        SetTextColor(dc, hot ? look::mainInk : look::ink);
        const int size = main_.px(10);
        drawIcon(dc, icon, (r.left + r.right - size) / 2, (r.top + r.bottom - size) / 2, size);
    }
}

LRESULT Frame::hitTest(POINT p) const {
    const auto edge = DefWindowProcW(window_, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y));
    if (edge != HTCLIENT) return edge;
    ScreenToClient(window_, &p);
    if (p.y >= main_.px(kTitle)) return HTCLIENT;
    for (int hit : {HTCLOSE, HTMAXBUTTON, HTMINBUTTON}) if (RECT r = captionButton(hit); PtInRect(&r, p) && (p.y >= frameHeight(window_) / 2 || IsZoomed(window_))) return hit;
    RECT area;
    GetClientRect(window_, &area);
    if (p.y < frameHeight(window_) && !IsZoomed(window_)) return p.x < main_.px(12) ? HTTOPLEFT : p.x > area.right - main_.px(12) ? HTTOPRIGHT : HTTOP;
    return HTCAPTION;
}

void Frame::systemMenu(POINT p) {
    auto menu = GetSystemMenu(window_, FALSE);
    const bool big = IsZoomed(window_);
    for (auto [id, on] : {std::pair{SC_RESTORE, big}, {SC_MOVE, !big}, {SC_SIZE, !big}, {SC_MAXIMIZE, !big}}) EnableMenuItem(menu, id, on ? MF_ENABLED : MF_GRAYED);
    if (auto chosen = TrackPopupMenu(menu, TPM_RETURNCMD, p.x, p.y, 0, window_, nullptr)) PostMessageW(window_, WM_SYSCOMMAND, chosen, 0);
}

int Frame::menu(POINT p, std::initializer_list<std::pair<int, std::pair<Icon, const wchar_t*>>> entries) {
    auto menu = CreatePopupMenu();
    std::vector<HBITMAP> pictures;
    for (auto& [id, what] : entries) {
        if (!id) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); continue; }
        AppendMenuW(menu, MF_STRING, id, what.second);
        MENUITEMINFOW i{sizeof i, MIIM_BITMAP};
        pictures.push_back(i.hbmpItem = iconBitmap(what.first, GetSystemMetricsForDpi(SM_CXSMICON, main_.dpi()) * 9 / 8));
        SetMenuItemInfoW(menu, id, FALSE, &i);
        // What cannot be done now is gray, as its button is
        if (auto button = main_.item(id); button ? !IsWindowEnabled(button) : id == IDC_UP_ERASE && !canErase()) EnableMenuItem(menu, id, MF_GRAYED);
    }
    SetForegroundWindow(window_);
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, p.x, p.y, 0, window_, nullptr);
    DestroyMenu(menu);
    for (auto b : pictures) DeleteObject(b);
    return chosen;
}

void Frame::command(int id, int code) {
    if (id == IDCANCEL || id == IDOK) return;             // Escape stops nothing by itself: hours of work must not hang on one key
    if (code == EN_CHANGE || code == EN_KILLFOCUS || code == CBN_SELCHANGE) {
        switch (id) {
        case IDC_FILTER: if (code == EN_CHANGE) images_.filter = home_.text(IDC_FILTER), showHome(); return;
        case IDC_NAME: case IDC_SAVE:
            takeChoices();
            if (code == EN_CHANGE) changedOrder(), show();
            else if (!saveChoices(choices_)) log(L"The settings cannot be written.");
            if (code == EN_KILLFOCUS) askSpace();
            return;
        case IDC_TO:
            if (code == EN_CHANGE) place_.dir = typedPlace(), copied_.clear(), changePlace(), showCopy();
            else saveChoices(choices_);
            return;
        case IDC_WIM: if (int i = ComboBox_GetCurSel(copy_.item(IDC_WIM)); code == CBN_SELCHANGE && i >= 0 && i < (int)wims_.size()) wim_ = wims_[i].path, copied_.clear(), lookAtWim(), showCopy(); return;
        case IDC_TO_DRIVE: if (int i = ComboBox_GetCurSel(copy_.item(IDC_TO_DRIVE)); code == CBN_SELCHANGE && i >= 0 && i < (int)drives_.size()) drive_ = drives_[i].root, place_.dir = withoutDrive(place_.dir), copied_.clear(), takeDrive(), changePlace(), saveChoices(choices_), showCopy(); return;
        case IDC_DISM_MODE: if (int i = ComboBox_GetCurSel(copy_.item(IDC_DISM_MODE)); code == CBN_SELCHANGE && i >= 0 && i <= 2) repairMode_ = (RepairMode)i, showCopy(); return;
        }
        return;
    }
    if (code != BN_CLICKED) return;
    switch (id) {
    case IDC_MENU: return mainMenu();
    case IDC_NAV_HOME: return go(Page::Home);
    case IDC_NAV_UPDATES: return go(Page::Updates);
    case IDC_NAV_APPLY: return go(Page::Apply);
    case IDC_NAV_COPY: case IDC_TO_COPY: return go(Page::Copy);
    case IDC_SLIM: slim_ = !slim_; return main_.arrange();

    case IDC_ADD_FILE: return addFiles();
    case IDC_ADD_DIR: return addDirectory();
    case IDC_WORK: return openFolder(choices_.work, false);
    case IDC_LOAD: return button_ == LoadButton::Load ? load() : unload();
    case IDC_RENAME: return rename();
    case IDC_WHERE:
        if (auto t = selectedTemp()) return openFolder(t->path, false);
        if (auto r = selectedRow()) return r->image == kNone ? openFolder(r->folder, false) : openFolder(images_.images[r->image].path, true);
        return;
    case IDC_EXPAND: case IDC_COLLAPSE:
        images_.closed.clear();
        for (auto& i : images_.images) {
            i.open = id == IDC_EXPAND;
            if (id == IDC_COLLAPSE && !i.dir.empty()) images_.closed.insert(i.dir);
        }
        return showHome();
    case IDC_REFRESH: return refresh();
    case IDC_FORGET: return forget();
    case IDC_DELETE: return remove();

    case IDC_UP_FILE:
        return dialog([this] {
            auto files = pickFiles(window_, L"Updates to add", L"Windows updates (*.msu, *.cab)", L"*.msu;*.cab", true);
            if (!files.empty()) addUpdateFiles(files);
        });
    case IDC_UP_DIR: return addUpdateDirectory();
    case IDC_UP_DOWNLOAD: return openDownload();
    case IDC_UP_SXS: return addIsoSxs();
    case IDC_UP_WHERE: if (update_ >= 0 && update_ < (int)added_.size()) openFolder(added_[update_].info.file, true); return;
    case IDC_UP_OFF: return takeOff();
    case IDC_UP_ERASE: return eraseUpdate();
    case IDC_UP_RESET: added_.clear(), update_ = -1; changedOrder(); return show();

    case IDC_PART_DISPLAY: case IDC_PART_EDITION: case IDC_PART_MMYY: case IDC_PART_MMDDYY: {
        const bool on = Button_GetCheck(apply_.item(id)) == BST_CHECKED;
        auto& n = choices_.naming;
        if (id == IDC_PART_EDITION) n.edition = on;
        else if (id == IDC_PART_DISPLAY) n.version = on ? VersionPart::Display : VersionPart::None;
        else n.date = !on ? DatePart::None : id == IDC_PART_MMYY ? DatePart::MonthYear : DatePart::MonthDayYear;
        saveChoices(choices_);
        changedOrder();
        return show();
    }
    case IDC_SAVE_BROWSE:
        return dialog([this] {
            auto folder = pickFolder(window_, L"Folder for the WIM", choices_.saveIn);
            if (folder.empty()) return;
            SetWindowTextW(apply_.item(IDC_SAVE), folder.c_str());
            saveChoices(choices_);
            askSpace();
        });
    case IDC_PROCESS: return process();
    case IDC_STOP: return stop(Busy::Build);
    case IDC_UNLOAD: return unload();
    case IDC_DONE: return drop();

    case IDC_TO_SHARE: case IDC_TO_FOLDER: case IDC_TO_USB:
        choices_.target = id == IDC_TO_SHARE ? Target::Share : id == IDC_TO_FOLDER ? Target::Folder : Target::Usb;
        copied_.clear();
        saveChoices(choices_);
        showPlace();
        if (id == IDC_TO_USB) refreshDrives();
        return showCopy();
    case IDC_TO_BROWSE:
        return dialog([this] {
            auto folder = pickFolder(window_, L"Folder to copy the WIM to", target());
            if (folder.empty()) return;
            if (choices_.target != Target::Usb) place_.dir = cleanFolder(folder);
            else if (const auto why = pickedUsb(folder, drives_, drive_, place_.dir); !why.empty()) return showText(window_, L"This folder cannot be used.", why, false);
            copied_.clear();
            takeDrive();
            changePlace();
            saveChoices(choices_);
            showCopy();
        });
    case IDC_WITH_LIST: case IDC_RETIRE: case IDC_WITH_WINPE: case IDC_ALWAYS: case IDC_FORGET_PLACE: {
        const bool on = Button_GetCheck(copy_.item(id)) == BST_CHECKED;
        if (id == IDC_WITH_LIST) place_.list = on, copied_.clear(), changePlace();
        else if (id == IDC_RETIRE) place_.retire = on, copied_.clear(), changePlace();
        else if (id == IDC_WITH_WINPE) place_.winpeScript = on, copied_.clear(), changePlace();
        else if (id == IDC_FORGET_PLACE) forgetPlace(choices_, family_, place_), always_ = false, showDrive();
        else keepPlace(choices_, family_, place_, on), always_ = on && isSaved(choices_, family_, place_), showDrive();
        if (!saveChoices(choices_)) log(L"The settings cannot be written.");
        return showCopy();
    }
    case IDC_COPY: case IDC_COPY_BAR: return copy();
    case IDC_COPY_STOP: return stop(Busy::Copy);
    }
}

void Frame::go(Page page) {
    if (!ready()) page = Page::Home;
    const auto from = std::exchange(page_, page);
    if (from == page) return;
    // That was one copy to another place, and the user has seen how it ended: the next time the page offers the saved one
    if (from == Page::Copy && !always_ && hasPlace(choices_, family_) && busy_ != Busy::Copy && !copied_.empty() && copiedTone_ == Tone::Good) copied_.clear(), placeOf_.reset();
    if (page == Page::Home) refreshTemps();
    if (page == Page::Apply) askSpace();
    if (page == Page::Copy) refreshWims(), refreshDrives();
    show();
}

void Frame::openFolder(const std::wstring& first, bool select, const std::wstring& orElse, std::function<void(const std::wstring&)> failed) {
    // On a worker: a server that is gone would stop the window
    post(Light, [first, select, orElse](Progress&) {
        const auto& path = orElse.empty() || present(first) ? first : orElse;
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
        struct End { ~End() { CoUninitialize(); } } end;
        if (GetFileAttributesW(longPath(path).c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_ACCESS_DENIED) throw Error("This is not there: " + utf8(path));
        if (select ? !showInExplorer(path) : (INT_PTR)ShellExecuteW(nullptr, L"explore", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) throw Error("Explorer cannot open " + utf8(path) + ".");
    }, [this, failed = std::move(failed)](std::exception_ptr e) { if (e && !wasCancelled(e)) failed ? failed(errorOf(e)) : tell(L"The folder cannot be opened.", errorOf(e)); });
}

// ---------------------------------------------------------------- What is shown

void Frame::show() {
    if (!workers_[Net] || !IsWindow(window_)) return;
    if (!ready()) page_ = Page::Home;
    showHome();
    if (ready()) showUpdates(), showApply(), showCopy();
    showFrame();
    keepFocus();
}

void Frame::showFrame() {
    auto percent = [&]() -> std::wstring { return busy_ == Busy::Build && run_ ? std::to_wstring((int)run_->best) + L" %" : L""; };
    auto count = [](size_t n) { return n ? std::to_wstring(n) : L""; };
    main_.face(IDC_NAV_HOME, Icon::Home, L"Home", count(images_.images.size()), page_ == Page::Home);
    main_.face(IDC_NAV_UPDATES, Icon::Updates, L"Updates", count(added_.size()), page_ == Page::Updates);
    main_.face(IDC_NAV_APPLY, Icon::Go, L"Apply", percent(), page_ == Page::Apply);
    main_.face(IDC_NAV_COPY, Icon::Copy, L"Copy", L"", page_ == Page::Copy);

    auto news = workers_[Heavy]->takeNews(), light = workers_[Light]->takeNews();
    auto part = [](const Worker::News& n) { return n.total ? L" " + std::to_wstring((int)(std::min(n.done, n.total) * 100.0 / n.total)) + L" %" : L""; };
    std::wstring s = status_;
    if (closing_) s = L"Stopping, then the window closes. This can take a moment...";
    else if (stopping_) s = L"Stopping. This can take a moment...";
    else if (busy_ == Busy::Build && run_) s = L"Building the WIM: " + percent();
    else if (busy_ == Busy::Copy) s = (news.step ? news.what : L"Copying") + (news.step ? part(news) : L"");
    else if (loaded_ && loaded_->staging) s = !loaded_->begun ? L"Reading the image..." : (loaded_->deleting ? L"Deleting the folder from before: " : L"Making the temporary WinSxS folder: ") + std::to_wstring((int)(loaded_->part * 100)) + L" %";
    else if (dropping_) s = L"Deleting the temporary WinSxS folder: " + std::to_wstring((int)(dropping_->part * 100)) + L" %";
    else if (jobs_[Light] && light.step && light.what == kRights) s = L"Setting the rights of the folders, only this once:" + (light.total ? part(light) : L" " + std::to_wstring(light.done) + L" files");
    else if (planning_) s = L"Reading the image...";
    else if (looking_) s = light.step ? light.what : L"Looking into the updates...";
    else if (reading_) s = L"Reading images: " + std::to_wstring(reading_) + L" left";
    main_.text(IDC_STATUS, s);
    main_.text(IDC_EDITION, loaded_ ? loaded_->edition.name + L" " + versionOf(loaded_->edition) + L" " + loaded_->edition.arch + L" - 10.0." + buildOf(loaded_->edition) : wide(FORGE_VERSION_TEXT) + (FORGE_TEST_BUILD ? L" test build" : L""));

    const bool still = !closing_, idle = still && busy_ == Busy::None && !dropping_, building = busy_ == Busy::Build;
    auto temp = selectedTemp();
    auto row = temp ? nullptr : selectedRow();
    auto can = actionsOf(images_, row);
    // What is being staged or built from must stay where it is
    const bool used = row && row->image != kNone && inUse(images_.images[row->image].path);
    const bool own = temp && inUse(temp->path);
    main_.enable(IDC_RENAME, still && can.rename && !used);
    main_.enable(IDC_WHERE, still && (temp || can.where));
    main_.enable(IDC_FORGET, still && can.forget);
    main_.enable(IDC_DELETE, still && (temp ? !own && !dropping_ : can.remove && !used));
    main_.enable(IDC_REFRESH, still);
    const bool update = update_ >= 0 && update_ < (int)added_.size();
    main_.enable(IDC_UP_WHERE, still && update);
    main_.enable(IDC_UP_OFF, still && update && !building);
    main_.enable(IDC_UP_RESET, still && !added_.empty() && !building);
    main_.enable(IDC_PROCESS, still && loaded_ && applyProblem().empty());
    main_.enable(IDC_STOP, still && !stopping_);
    main_.enable(IDC_COPY_STOP, still && !stopping_);
    const bool staging = loaded_ && loaded_->staging;
    main_.face(IDC_UNLOAD, staging ? Icon::Close : Icon::Refresh, staging ? L"Cancel" : L"Unload");
    main_.enable(IDC_UNLOAD, still && loaded_ && (busy_ == Busy::None || staging) && !stopping_ && !dropping_ && !planning_);
    const bool file = row && row->kind == RowKind::File && loaded_ && NoCaseEqual()(images_.images[row->image].path, loaded_->image.path);
    button_ = loadButton(loaded_.has_value(), staging, (row && row->loaded) || file || (loaded_ && temp && NoCaseEqual()(temp->path, loaded_->place)), row || temp);
    if (button_ == LoadButton::Load) main_.face(IDC_LOAD, Icon::Load, L"Load"), main_.enable(IDC_LOAD, idle && !looking_ && can.load);
    else main_.face(IDC_LOAD, staging ? Icon::Close : Icon::Refresh, staging ? L"Cancel" : L"Unload"), main_.enable(IDC_LOAD, IsWindowEnabled(main_.item(IDC_UNLOAD)));
    main_.enable(IDC_COPY_BAR, IsWindowEnabled(copy_.item(IDC_COPY)));
    main_.text(IDC_AI, !ai_ ? L"" : ai_->clients() ? L"AI is connected" : L"AI may read");
    main_.arrange();
    tellAi();
}

void Frame::showNews() {
    auto news = workers_[Heavy]->takeNews();
    auto partOf = [](const Worker::News& n) { return n.step && n.total ? std::min(n.done, n.total) / (double)n.total : 0; };
    const double part = partOf(news);
    const bool deleting = news.what == L"Deleting";
    if (loaded_ && loaded_->staging && loaded_->begun && news.step && (deleting || news.what == L"Creating files" || news.what == L"Extracting")) {
        // About a fifth of the time goes into the empty files, before the first byte
        const double all = deleting ? part : news.what == L"Extracting" ? 0.2 + 0.8 * part : 0.2 * part;
        if (std::exchange(loaded_->deleting, deleting) != deleting) loaded_->part = 0;
        loaded_->part = std::max(loaded_->part, all);
        if (page_ == Page::Home) showHome();
    }
    if (dropping_) {
        if (auto light = workers_[Light]->takeNews(); light.what == L"Deleting") dropping_->part = std::max(dropping_->part, partOf(light));
        if (page_ == Page::Home) showHome();
    }
    if (run_ && busy_ == Busy::Build) {
        run_->part = part;
        run_->what = news.step ? news.what : L"";
        run_->best = std::max(run_->best, (double)percentOf(run_->now, run_->steps.size(), part));
        if (page_ == Page::Apply) showSteps();
    }
    if (busy_ == Busy::Copy && page_ == Page::Copy) showCopy();
    showFrame();
}

void Frame::keepFocus() {
    auto usable = [](HWND w) { return w && IsWindowEnabled(w) && IsWindowVisible(w); };
    auto focus = GetFocus();
    if (GetActiveWindow() != window_ || (focus != window_ && usable(focus))) return;
    const int pages[] = {IDC_NAV_HOME, IDC_NAV_UPDATES, IDC_NAV_APPLY, IDC_NAV_COPY};
    SetFocus(main_.item(pages[(int)page_]));
}

// ---------------------------------------------------------------- Work and dialogs

void Frame::post(Thread t, std::function<void(Progress&)> work, std::function<void(std::exception_ptr)> after) {
    if (closing_) return;
    jobs_[t]++;
    SetTimer(window_, 1, 100, nullptr);
    workers_[t]->post(std::move(work), [this, t, after = std::move(after)](std::exception_ptr e) {
        jobs_[t]--;
        if (!jobs_[Heavy] && !jobs_[Light] && !jobs_[Net]) KillTimer(window_, 1);
        if (closing_) {
            if (!jobs_[Heavy]) DestroyWindow(window_);
            return;
        }
        after(e);
        if (!closing_) show();
    });
}

void Frame::dialog(std::function<void()> f) {
    dialogs_.push_back(std::move(f));
    if (dialogOpen_) return;
    dialogOpen_ = true;
    struct End { Frame& f; ~End() { f.dialogOpen_ = false; } } end{*this};
    while (!dialogs_.empty() && IsWindow(window_)) {
        auto next = std::move(dialogs_.front());
        dialogs_.pop_front();
        try { next(); }
        catch (const std::exception& e) { showText(window_, L"That did not work.", wide(e.what()), false); }
    }
}

void Frame::tell(const std::wstring& main, const std::wstring& more, bool good) {
    log(main + (more.empty() ? L"" : L"\n" + more));
    if (!good) lastError_ = stamp() + L"  " + main + (more.empty() ? L"" : L" " + more), tellAi();
    dialog([=, this] { showText(window_, main, more, good); });
}

void Frame::guard(const std::vector<std::wstring>& used, Progress& p) { workers_[Light]->inWindow([this, now = guardOwn(used, p)] { theirs_ = now; }); }

void Frame::question(LPARAM l) {
    dialog([this, asked = Worker::asked(l)] { const Answer answer = !closing_ && !stopping_ ? askUser(window_, asked->question, true) : Answer::No; workers_[Heavy]->answer(*asked, answer); });
}

void Frame::stop(Busy what) {
    dialog([this, what] {
        if (!askUser(window_, stopQuestion(what, false))) return;
        if (busy_ != Busy::None) {                   // else it has ended while the question was there
            stopping_ = true;
            workers_[Heavy]->cancel();
        }
        show();
    });
}

bool Frame::inUse(const std::wstring& path) const {
    if (!loaded_ || busy_ == Busy::None) return false;
    NoCaseEqual same;
    return same(path, loaded_->place) || same(path, loaded_->image.path) || (busy_ == Busy::Stage && (same(path, loaded_->oldPlace) || same(path, loaded_->oldImage)));
}

void Frame::close() {
    if (closing_) return;
    if (dialogOpen_) return (void)SetForegroundWindow(GetLastActivePopup(window_));            // that one first
    dialog([this] {
        const auto what = busy_;
        if (what != Busy::None) {
            if (!askUser(window_, stopQuestion(what, true))) return;
            if (busy_ != what) return;               // it has ended meanwhile, or the next one has begun: that is to be seen first
        }
        else if (dropping_ && !askUser(window_, {L"Close the program? A temporary folder is still being deleted.", L"What is left of it then stays on the disk. The list on Home shows it the next time, where you can delete it."})) return;
        leave();
    });
}

void Frame::leave() {
    if (loaded_) takeChoices(), saveChoices(choices_);
    closing_ = true;
    ai_.reset();
    RemovePropW(window_, instanceName().c_str());         // a second start waits until this one has ended
    dialogs_.clear();
    for (auto& w : workers_) w->cancel();
    if (!jobs_[Heavy]) return (void)DestroyWindow(window_);                    // the others end behind the closed window
    show();
}

}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show) {
    // The setup looks for it when it cannot list the running programs, also those of another user of this PC. Setups up to 0.08 always do
    SECURITY_ATTRIBUTES all{sizeof all};
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &all.lpSecurityDescriptor, nullptr);
    CreateMutexW(&all, FALSE, L"Global\\WinSxSForge");
    for (int i = 1; i < __argc; i++) if (!wcscmp(__wargv[i], L"--ai")) return forge::runAi();
    if (forge::isSecondStart()) return 0;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    forge::readTheme();
    forge::darkMenus();
    forge::watchForCrashes([] {
        MessageBoxW(nullptr, L"WinSxSForge has crashed and must close. A dump was saved.\n\nStart it again, open the menu at the top left, and choose Make a report.", L"WinSxSForge", MB_ICONERROR | MB_SETFOREGROUND);
    });
    int code = 1;
    try { code = forge::Frame(show).run(); }
    catch (...) { MessageBoxW(nullptr, L"WinSxSForge cannot start. There may not be enough memory.", L"WinSxSForge", MB_ICONERROR); }
    CoUninitialize();
    return code;
}
