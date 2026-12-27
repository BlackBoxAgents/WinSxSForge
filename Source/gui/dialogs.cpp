#include "dialogs.h"
#include <algorithm>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wrl.h>

namespace forge {

using Microsoft::WRL::ComPtr;

namespace {

ComPtr<IFileOpenDialog> openDialog(const wchar_t* title, DWORD more) {
    ComPtr<IFileOpenDialog> dialog;
    DWORD options = 0;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || FAILED(dialog->GetOptions(&options))) throw Error("Windows cannot show the dialog to choose a file.");
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | more);
    dialog->SetTitle(title);
    return dialog;
}

std::wstring pathOf(IShellItem& item) {
    LPWSTR path = nullptr;
    if (FAILED(item.GetDisplayName(SIGDN_FILESYSPATH, &path))) return L"";
    std::wstring s = path;
    CoTaskMemFree(path);
    return s;
}

}

// ---------------------------------------------------------------- Sheet

Sheet::Sheet(HWND owner, std::wstring title, int width) : owner_(owner), title_(std::move(title)), full_(width), width_(width) {}

int Sheet::run() {
    struct { DLGTEMPLATE t; WORD menu, kind, title; } empty{{WS_POPUP | WS_CLIPCHILDREN, WS_EX_CONTROLPARENT, 0, 0, 0, 10, 10}, 0, 0, 0};
    // Darkens the window behind. It is no part of what a screen reader reads
    RECT r;
    GetWindowRect(owner_, &r);
    HWND veil = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, WC_STATICW, nullptr, WS_POPUP | WS_DISABLED | SS_BLACKRECT, r.left, r.top, r.right - r.left, r.bottom - r.top, owner_, nullptr, nullptr, nullptr);
    if (veil) {
        const DWORD corners = 2;                          // DWMWCP_ROUND, as the window behind
        DwmSetWindowAttribute(veil, 33, &corners, sizeof corners);
        SetLayeredWindowAttributes(veil, 0, 0x90, LWA_ALPHA);
        if (IsWindowVisible(owner_) && !IsIconic(owner_)) ShowWindow(veil, SW_SHOWNA);
    }
    struct End { HWND w; ~End() { if (w) DestroyWindow(w); } } end{veil};
    const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &empty.t, owner_, procedure, (LPARAM)this);
    if (result == -1) throw Error("Windows cannot show a dialog.");
    return (int)result;
}

INT_PTR CALLBACK Sheet::procedure(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) SetWindowLongPtrW(window, DWLP_USER, l);
    auto self = (Sheet*)GetWindowLongPtrW(window, DWLP_USER);
    if (!self) return FALSE;
    try {
        LRESULT result = 0;
        if (m == WM_INITDIALOG) return self->created(window);
        if (self->panel_.window() && self->panel_.handle(m, w, l, result)) {
            if (m == WM_CTLCOLOREDIT || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLORLISTBOX) return result;
            SetWindowLongPtrW(window, DWLP_MSGRESULT, result);
            return TRUE;
        }
        switch (m) {
        case WM_NCHITTEST: {                              // it can be moved by its head
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(window, &p);
            if (p.y >= self->panel_.px(kHead)) return FALSE;
            SetWindowLongPtrW(window, DWLP_MSGRESULT, HTCAPTION);
            return TRUE;
        }
        case WM_DPICHANGED:
            self->panel_.setDpi(LOWORD(w));
            if (std::exchange(self->scaling_, true)) return TRUE;             // its new size put it back on the other screen: no second round
            self->resize(false, (const RECT*)l);
            if (self->panel_.dpi() != LOWORD(w)) self->resize();
            self->scaling_ = false;
            return TRUE;
        case WM_EXITSIZEMOVE: if (MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) != self->screen_) self->resize(); return TRUE;           // a screen of the same scale can still be narrower
        case WM_COMMAND:
            if (LOWORD(w) == IDCANCEL && HIWORD(w) == BN_CLICKED) { if (self->mayClose()) self->end(IDCANCEL); }
            else self->command(LOWORD(w), HIWORD(w));
            return TRUE;
        case WM_TIMER: self->tick(); return TRUE;
        }
    }
    catch (const std::exception& e) { showText(window, L"That did not work.", wide(e.what()), false); }
    catch (...) { MessageBeep(MB_ICONWARNING); }          // none may get into Windows' code
    return FALSE;
}

INT_PTR Sheet::created(HWND window) {
    window_ = window;
    SetDialogDpiChangeBehavior(window, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
    SetWindowTextW(window, title_.c_str());
    darken(window);
    const DWORD corners = 2;                              // DWMWCP_ROUND
    DwmSetWindowAttribute(window, 33, &corners, sizeof corners);
    panel_.use(window, &look::sheet);
    make();
    panel_.label(kTitle, title_);
    panel_.button(IDCANCEL, Kind::Flat, Icon::Close, L"Close", L"Close");
    panel_.layout = [this](int w, int) {
        panel_.box(0, 0, w, 5000, look::sheet, look::sheet, 0);
        panel_.box(0, 0, w, kHead, look::field, kTopLeft | kTopRight, 0);
        panel_.put(kTitle, 16, 8, w - 80, 36);
        panel_.put(IDCANCEL, w - 50, 8, 42, 36);
        return arrange(16, kHead + 16, w - 32) + 16;
    };
    panel_.paintMore = [this](HDC dc) {
        RECT r;
        GetClientRect(window_, &r);
        FrameRect(dc, &r, brushOf(look::sheetLine));
    };
    resize(true);
    if (auto first = focus()) return SetFocus(first), FALSE;
    return TRUE;
}

static RECT areaOf(HMONITOR monitor) {
    MONITORINFO screen{sizeof screen};
    GetMonitorInfoW(monitor, &screen);
    return screen.rcWork;
}

int Sheet::room() const { const auto area = areaOf(screen_ ? screen_ : MonitorFromWindow(owner_, MONITOR_DEFAULTTONEAREST)); return panel_.dip(area.bottom - area.top); }

void Sheet::resize(bool place, const RECT* to) {
    screen_ = to ? MonitorFromRect(to, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(place ? owner_ : window_, MONITOR_DEFAULTTONEAREST);
    const auto area = areaOf(screen_);
    width_ = std::min(full_, panel_.dip(area.right - area.left));
    const int high = panel_.px(panel_.layout(width_, 0)), wide = panel_.px(width_);
    RECT r;
    GetWindowRect(place ? owner_ : window_, &r);
    if (to) r = *to;
    GUITHREADINFO now{sizeof now};
    if (to && GetGUIThreadInfo(GetCurrentThreadId(), &now) && (now.flags & GUI_INMOVESIZE)) {                 // while it is dragged it stays under the mouse
        SetWindowPos(window_, nullptr, r.left, r.top, wide, high, SWP_NOZORDER | SWP_NOACTIVATE);
        return panel_.arrange();
    }
    const int x = place ? (r.left + r.right - wide) / 2 : r.left, y = place ? r.top + panel_.px(80) : r.top;
    SetWindowPos(window_, nullptr, std::clamp(x, (int)area.left, std::max((int)area.right - wide, (int)area.left)), std::clamp(y, (int)area.top, std::max((int)area.bottom - high, (int)area.top)), wide, high, SWP_NOZORDER | SWP_NOACTIVATE);
    panel_.arrange();
}

int Sheet::footer(int x, int y, int w, std::initializer_list<int> buttons) {
    int right = x + w;
    for (auto b = std::rbegin(buttons); b != std::rend(buttons); ++b) {
        const int wide = std::max(panel_.width(*b), 56);
        panel_.put(*b, right -= wide, y, wide, 36);
        right -= 8;
    }
    return right;
}

// ---------------------------------------------------------------- Messages

namespace {

std::wstring withReturns(std::wstring s) {
    std::erase(s, L'\r');
    for (size_t at = 0; (at = s.find(L'\n', at)) != s.npos; at += 2) s.insert(at, 1, L'\r');
    return s;
}

class Message : public Sheet {
public:
    Message(HWND owner, const Say& say) : Sheet(owner, say.title), say_(say) {}
private:
    enum { kText = 900, kMore, kList };
    void make() override {
        panel_.label(kText, say_.text, {Tone::Ink, say_.icon == Icon::Logo ? Font::Head : Font::Text, true});
        panel_.label(kMore, say_.more, {Tone::Mute, Font::Text, true});
        if (!say_.list.empty()) {
            const auto text = withReturns(say_.list);
            high_ = panel_.dip(textHeight(fontsOf(panel_.dpi()).text, text, panel_.px(width_ - 32 - 24 - 20))) + 2;
            auto list = panel_.edit(kList, say_.title, L"", ES_MULTILINE | ES_READONLY | (high_ > kMost ? WS_VSCROLL : 0));
            SendMessageW(list, EM_SETLIMITTEXT, 0, 0);
            SetWindowTextW(list, text.c_str());
        }
        for (auto& b : say_.buttons) {
            auto w = panel_.button(b.first, b.first == say_.main ? Kind::Main : Kind::Second, Icon::None, b.second);
            if (b.first == say_.main) SetWindowLongW(w, GWL_STYLE, GetWindowLongW(w, GWL_STYLE) | BS_DEFPUSHBUTTON), SendMessageW(window_, DM_SETDEFID, b.first, 0);
        }
    }
    int arrange(int x, int y, int w) override {
        const int size = say_.icon == Icon::Logo ? 44 : 32, left = x + size + 10, wide = w - size - 10;
        const int text = panel_.height(kText, wide), more = panel_.height(kMore, wide), all = text + (more ? more + 4 : 0), high = std::max(all, size);
        panel_.icon(x, y + (more > 60 ? 0 : (high - size) / 2), size, say_.icon);
        panel_.put(kText, left, y + (high - all) / 2, wide, text);
        if (more) panel_.put(kMore, left, y + (high - all) / 2 + text + 4, wide, more);
        y += high + 14;
        if (high_) {
            const int list = std::min(high_, kMost);
            panel_.box(x, y, w, list + 16, look::field, dark() ? look::field : look::line, 7);
            panel_.put(kList, x + 12, y + 8, w - 16, list);
            y += list + 16 + 14;
        }
        int right = x + w;
        for (auto b = say_.buttons.rbegin(); b != say_.buttons.rend(); ++b) {
            const int wide_ = std::max(panel_.width(b->first), 56);
            panel_.put(b->first, right -= wide_, y, wide_, 36);
            right -= 8;
        }
        return y + 36;
    }
    void command(int id, int code) override { if (code == BN_CLICKED && std::ranges::any_of(say_.buttons, [&](auto& b) { return b.first == id; })) end(id); }
    HWND focus() override { return panel_.item(say_.main); }
    static constexpr int kMost = 240;
    const Say& say_;
    int high_ = 0;
};

}

int show(HWND owner, const Say& say) { return Message(owner, say).run(); }

void showText(HWND owner, const std::wstring& main, const std::wstring& more, bool good) { show(owner, {L"WinSxSForge", main, L"", more, good ? Icon::Info : Icon::Warning, {{IDOK, L"OK"}}, IDOK}); }

Answer askUser(HWND owner, const Question& q, bool list) {
    Say say{L"WinSxSForge", q.main, list ? L"" : q.more, list ? q.more : L"", Icon::Warning, {{IDYES, L"Yes"}, {IDNO, L"No"}}, IDNO};
    if (q.retry) say.buttons = {{IDRETRY, L"Try again"}, {IDNO, L"Cancel"}}, say.main = IDRETRY;
    if (q.retry && q.goOn) say.buttons = {{IDRETRY, L"Try again"}, {IDYES, L"Continue"}, {IDNO, L"Stop"}};
    const int pressed = show(owner, say);
    return pressed == IDRETRY ? Answer::Retry : pressed == IDYES ? Answer::Yes : Answer::No;
}

bool offerCatalog(HWND owner, const std::wstring& text) {
    return show(owner, {L"The catalog cannot be read", text, L"", L"", Icon::Warning, {{IDYES, L"Open the catalog website"}, {IDNO, L"Close"}}, IDNO}) == IDYES;
}

std::wstring pickFolder(HWND owner, const wchar_t* title, const std::wstring& start) {
    auto dialog = openDialog(title, FOS_PICKFOLDERS);
    ComPtr<IShellItem> item;
    // Looking for a folder on a server that is gone would stop the window for a minute
    bool network = start.starts_with(L"\\\\") || GetDriveTypeW(start.substr(0, 3).c_str()) == DRIVE_REMOTE;
    if (!start.empty() && !network && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) dialog->SetFolder(item.Get());
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(item.ReleaseAndGetAddressOf()))) return L"";
    return pathOf(*item.Get());
}

std::vector<std::wstring> pickFiles(HWND owner, const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, bool several) {
    auto dialog = openDialog(title, FOS_FILEMUSTEXIST | (several ? FOS_ALLOWMULTISELECT : 0));
    COMDLG_FILTERSPEC type{kind, pattern};
    dialog->SetFileTypes(1, &type);
    std::vector<std::wstring> files;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count))) return files;
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        if (FAILED(items->GetItemAt(i, &item))) continue;
        if (auto path = pathOf(*item.Get()); !path.empty()) files.push_back(path);
    }
    return files;
}

std::wstring pickSave(HWND owner, const wchar_t* title, const std::wstring& name) {
    ComPtr<IFileSaveDialog> dialog;
    ComPtr<IShellItem> item;
    DWORD options = 0;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || FAILED(dialog->GetOptions(&options))) throw Error("Windows cannot show the dialog to choose a file.");
    COMDLG_FILTERSPEC type{L"Zip files (*.zip)", L"*.zip"};
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(title);
    dialog->SetFileTypes(1, &type);
    dialog->SetDefaultExtension(L"zip");
    dialog->SetFileName(name.c_str());
    return FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)) ? L"" : pathOf(*item.Get());
}

namespace {

// The flags before a file is deleted say whether its disk has a Recycle Bin, but not whether the file fits into it. Only what comes after tells where it went
struct BinWatch : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink> {
    bool orStay = false, stays = false, moved = false;
    HRESULT result = S_OK;
    STDMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override { stays = orStay && !(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE); return stays ? E_ABORT : S_OK; }
    STDMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT e, IShellItem* there) override { result = e, moved = there != nullptr; return S_OK; }
    STDMETHODIMP StartOperations() override { return S_OK; }
    STDMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    STDMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    STDMETHODIMP ResetTimer() override { return S_OK; }
    STDMETHODIMP PauseTimer() override { return S_OK; }
    STDMETHODIMP ResumeTimer() override { return S_OK; }
};

}

bool toRecycleBin(HWND owner, const std::wstring& file, bool orStay) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) throw Error("Windows cannot delete files now.");
    struct End { ~End() { CoUninitialize(); } } end;
    ComPtr<IFileOperation> work;
    ComPtr<IShellItem> item;
    HRESULT e = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&work));
    auto watch = Microsoft::WRL::Make<BinWatch>();
    watch->orStay = orStay;
    DWORD cookie = 0;
    if (SUCCEEDED(e)) e = work->Advise(watch.Get(), &cookie);
    // Where a file cannot go to the Recycle Bin, Windows asks before it is gone for good
    if (SUCCEEDED(e)) e = work->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING | FOFX_EARLYFAILURE | FOF_SILENT);
    if (SUCCEEDED(e)) e = work->SetOwnerWindow(owner);
    if (SUCCEEDED(e)) e = SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(e)) e = work->DeleteItem(item.Get(), nullptr);
    const bool ready = SUCCEEDED(e);
    if (ready) e = work->PerformOperations();
    BOOL stopped = FALSE;
    if (SUCCEEDED(e)) work->GetAnyOperationsAborted(&stopped);
    if (ready && !present(file)) return watch->moved;     // what Windows returns does not tell: a file that was skipped is no error
    if (e == HRESULT_FROM_WIN32(ERROR_CANCELLED) || e == COPYENGINE_E_USER_CANCELLED || stopped || watch->stays) throw Cancelled{};
    if (SUCCEEDED(e)) e = watch->result;
    if (SUCCEEDED(e)) throw Cancelled{};
    throw Error(errorText("Cannot delete", file, HRESULT_FACILITY(e) == FACILITY_WIN32 ? HRESULT_CODE(e) : (unsigned long)e));
}

bool showInExplorer(const std::wstring& path) {
    PIDLIST_ABSOLUTE id = nullptr;
    if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &id, 0, nullptr))) return false;
    const bool ok = SUCCEEDED(SHOpenFolderAndSelectItems(id, 0, nullptr, 0));
    CoTaskMemFree(id);
    return ok;
}

}
