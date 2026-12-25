#include "controls.h"
#include <algorithm>
#include <utility>
#include <initguid.h>
#include <objbase.h>
#include <oleacc.h>
#include <uxtheme.h>
#include <windowsx.h>

namespace forge {

namespace {

constexpr int kPad = 9, kSelected = LVNI_SELECTED;

int dipOf(int pixels, UINT dpi) { return (pixels * 96 + (int)dpi - 1) / (int)dpi; }             // rounded up, so that a text fits

void nameIt(HWND window, const std::wstring& name) {
    IAccPropServices* names = nullptr;
    if (FAILED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&names)))) return;
    names->SetHwndPropStr(window, (DWORD)OBJID_CLIENT, CHILDID_SELF, PROPID_ACC_NAME, name.c_str());
    names->Release();
}

void write(HDC dc, HFONT font, const std::wstring& text, RECT r, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    if (text.empty() || r.left >= r.right) return;
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), (int)text.size(), &r, flags | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

void drawTick(HDC dc, const RECT& r, bool on, bool off, bool hot, UINT dpi) {
    const auto fill = !on ? hot && !off ? look::hot : look::field : off ? look::off : hot ? look::mainHot : look::accent;
    drawBox(dc, r, fill, on ? fill : off ? look::line : look::mute, MulDiv(3, dpi, 96));
    if (!on) return;
    SetTextColor(dc, dark() ? look::bar : look::mainInk);
    const int less = MulDiv(2, dpi, 96);
    drawIcon(dc, Icon::Tick, r.left + less, r.top + less, r.right - r.left - 2 * less);
}

// The text is written twice, each time only where its color can be read
void drawBar(HDC dc, HFONT font, const GridCell& c, RECT r, UINT dpi) {
    const int high = MulDiv(24, dpi, 96), pad = MulDiv(8, dpi, 96), round = MulDiv(4, dpi, 96);
    r.top = (r.top + r.bottom - high) / 2, r.bottom = r.top + high;
    RECT inner{r.left + pad, r.top, r.right - pad, r.bottom};
    const int split = c.failed ? r.left : r.left + MulDiv(r.right - r.left, c.part, 1000);
    auto side = [&](int from, int to, COLORREF fill, COLORREF ink) {
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, from, r.top, to, r.bottom);
        drawBox(dc, r, fill, c.failed ? look::bad : look::sheetLine, round);
        write(dc, font, c.text, inner, ink);
        write(dc, font, c.second, inner, ink, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        RestoreDC(dc, saved);
    };
    if (split > r.left) side(r.left, split, look::accent, dark() ? look::bar : look::mainInk);
    if (split < r.right) side(split, r.right, look::field, c.failed ? look::bad : look::ink);
}

void drawMark(HDC dc, Mark mark, const RECT& r, COLORREF ink, UINT dpi) {
    const int size = MulDiv(18, dpi, 96), less = MulDiv(4, dpi, 96), x = (r.left + r.right - size) / 2, y = (r.top + r.bottom - size) / 2;
    const RECT box{x, y, x + size, y + size};
    const bool plain = !dark() || mark == Mark::Tick;     // of one color, only the sign can be seen
    if (!plain) {
        const auto fill = mark == Mark::Question ? look::main : mark == Mark::Good ? look::go : mark == Mark::Bad ? RGB(201, 64, 77) : look::wait;
        drawBox(dc, box, fill, fill, size / 2);
    }
    SetTextColor(dc, plain ? ink : look::mainInk);
    if (mark == Mark::Question) write(dc, fontsOf(dpi).fine, L"?", box, plain ? ink : look::mainInk, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    else if (mark != Mark::None_) drawIcon(dc, mark == Mark::Bad ? Icon::Close : Icon::Tick, x + less, y + less, size - 2 * less);
}

struct Buffered {                                         // paints without flicker
    PAINTSTRUCT p; HDC screen, dc = nullptr; HPAINTBUFFER buffer; HWND window; RECT area{};
    explicit Buffered(HWND w) : window(w) {
        static thread_local const HRESULT ready = BufferedPaintInit();
        (void)ready;
        screen = BeginPaint(w, &p);
        GetClientRect(w, &area);
        buffer = BeginBufferedPaint(screen, &area, BPBF_COMPATIBLEBITMAP, nullptr, &dc);
        if (!buffer) dc = screen;
    }
    ~Buffered() { if (buffer) EndBufferedPaint(buffer, TRUE); EndPaint(window, &p); }
};

INT_PTR controlColor(HDC dc, COLORREF back, COLORREF text) {
    SetTextColor(dc, text);
    SetBkColor(dc, back);
    return (INT_PTR)brushOf(back);
}

// No exception may get into Windows' code
template <SUBCLASSPROC P> LRESULT CALLBACK safe(HWND w, UINT m, WPARAM a, LPARAM b, UINT_PTR id, DWORD_PTR p) {
    try { return P(w, m, a, b, id, p); }
    catch (...) { MessageBeep(MB_ICONWARNING); return 0; }
}

bool showsFocus(HWND w) { return GetFocus() == w && !(SendMessageW(w, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS); }

}

std::wstring textOf(HWND w) {
    std::wstring s(GetWindowTextLengthW(w), L'\0');
    s.resize(GetWindowTextW(w, s.data(), (int)s.size() + 1));
    return s;
}

// ---------------------------------------------------------------- Grid

void Grid::set(std::vector<GridRow> rows) {
    if (rows == rows_) return;
    const bool resized = rows.size() != rows_.size();
    RECT area;
    GetClientRect(list_, &area);
    if (resized) scrollBack((int)rows.size(), area.bottom);
    auto old = std::exchange(rows_, std::move(rows));
    if (resized) {
        fitted_ = 0;
        const bool was = std::exchange(setting_, true);
        ListView_SetItemCountEx(list_, (int)rows_.size(), LVSICF_NOSCROLL);
        setting_ = was;
        hover_ = -1;
    }
    fit();
    if (edit_) placeEdit();
    for (int i = 0; i < (int)rows_.size(); i++) {
        if (!resized && rows_[i] == old[i]) continue;
        ListView_RedrawItems(list_, i, i);
        if (!resized && (rows_[i].text != old[i].text || rows_[i].tick != old[i].tick || rows_[i].open != old[i].open || rows_[i].dot != old[i].dot)) NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, list_, OBJID_CLIENT, i + 1);
    }
}

// Before there are fewer rows or more room. Afterwards, Windows and fit() would both scroll back, to above the first row, and nothing is painted any more
void Grid::scrollBack(int rows, int height) {
    const int first = std::max(rows - std::max(height - px(headHeight()), 0) / std::max(px(rowHeight_), 1), 0);
    if (ListView_GetTopIndex(list_) > first) ListView_EnsureVisible(list_, first, FALSE);
}

int Grid::selected() const { return ListView_GetNextItem(list_, -1, kSelected); }

void Grid::select(int row) {
    if (row == selected()) return;
    const bool was = std::exchange(setting_, true);
    if (row < 0) { ListView_SetItemState(list_, -1, 0, LVIS_SELECTED); }
    else {
        ListView_SetItemState(list_, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list_, row, FALSE);
    }
    setting_ = was;
}

void Grid::setDpi(UINT dpi) {
    dpi_ = dpi;
    SendMessageW(list_, WM_SETFONT, (WPARAM)fontsOf(dpi).text, TRUE);
    // The height of the rows comes from the pictures, of which none is drawn. Windows adds one pixel
    auto old = ListView_SetImageList(list_, ImageList_Create(1, px(rowHeight_) - 1, ILC_COLOR, 1, 1), LVSIL_SMALL);
    if (old) ImageList_Destroy(old);
    fitted_ = 0;
    fit();
}

// As a table on a web page: each column gets what it needs, and all share what is left
void Grid::fit() {
    RECT area;
    GetClientRect(list_, &area);
    if (area.right <= 0) return;
    const auto font = fontsOf(dpi_).text;
    std::vector<int> needs(columns_.size()), texts(columns_.size());               // texts: without the name of the column
    for (size_t c = 1; c < columns_.size(); c++) {
        int need = 0;
        for (auto& r : rows_) if (c <= r.cells.size() && !r.cells[c - 1].text.empty() && r.cells[c - 1].mark == Mark::None && r.cells[c - 1].part < 0) need = std::max(need, textWidth(font, r.cells[c - 1].text));
        texts[c] = need + px(2 * kPad + 3);               // DrawText cuts a text that just fits
        need = std::max(texts[c], textWidth(font, columns_[c].name) + px(2 * kPad + 3));
        needs[c] = columns_[c].most ? std::min(need, px(columns_[c].most)) : need;
        needs[c] = std::max(needs[c], px(columns_[c].least));
    }
    if (!headHeight()) for (size_t c = 1; c < columns_.size(); c++) needs[c] = std::min(px(columns_[c].most), (int)area.right / 2);
    for (int i = 0; i < (int)rows_.size(); i++) {
        auto& r = rows_[i];
        if (std::ranges::all_of(r.cells, [](auto& c) { return c.text.empty(); })) continue;       // it can use the whole row
        int x = px(r.indent + (r.open >= 0 ? 30 : 0) + (r.tick >= 0 ? 25 : 0) + (r.icon != Icon::None ? 28 : 0));
        needs[0] = std::max(needs[0], x + textWidth(font, r.before + r.text + r.after) + px(2 * kPad));
    }
    int others = 0;
    for (size_t c = 1; c < needs.size(); c++) others += needs[c];
    const int all = needs[0] + others;
    if (all < area.right && headHeight() && needs[0]) {
        for (auto& n : needs) n = MulDiv(n, area.right, all);
        needs[0] = 0;                                     // what is left, below
    }
    else {
        const int least = std::min(needs[0], px(200));
        for (size_t c = 1; c < needs.size() && area.right - others < least; c++) {
            if (!columns_[c].most || !headHeight()) continue;
            const int less = std::min(needs[c] - px(70), least - ((int)area.right - others));
            if (less > 0) needs[c] -= less, others -= less;
        }
        needs[0] = std::max((int)area.right - others, least);
        // Still too wide: first the name, which has a tip, then what only the names of the columns need, then all others. Nothing is out of sight: a scroll bar at the bottom would take a row, the one at the right would come and go, and so on for ever
        if (int over = needs[0] + others - (int)area.right; over > 0) {
            const int name = std::clamp(needs[0] - px(columns_[0].least ? columns_[0].least : 130), 0, over);
            needs[0] -= name, over -= name;
            for (bool cut : {false, true}) {
                auto spare = [&](size_t c) { return std::max(needs[c] - std::max(cut ? 0 : texts[c], px(texts[c] > px(2 * kPad + 3) ? 48 : 30)), 0); };          // 30: a column with nothing in it
                int room = 0;
                for (size_t c = 1; c < needs.size(); c++) room += spare(c);
                for (size_t c = 1; c < needs.size() && over > 0 && room > 0; c++) {
                    const int its = spare(c), less = std::min(MulDiv(over, its, room), its);
                    needs[c] -= less, over -= less, room -= its;
                }
            }
        }
    }
    int sum = 0;
    for (size_t c = 1; c < needs.size(); c++) sum += needs[c];
    if (sum + needs[0] < area.right) needs[0] = std::max((int)area.right - sum, px(40));                  // without a gap from rounding
    // Numbers that count up must not make the columns tremble
    auto fits = [&](size_t c) { const int more = ListView_GetColumnWidth(list_, (int)c) - needs[c]; return more >= 0 && more < px(14); };
    bool keep = fitted_ == area.right;
    for (size_t c = 1; c < needs.size(); c++) keep = keep && fits(c);
    if (keep) return;
    fitted_ = area.right;
    // Those that get narrower first: if all together were too wide for a moment, a scroll bar would come and take the last row
    for (bool wider : {false, true}) for (int c = 0; c < (int)needs.size(); c++) {
        const int now = ListView_GetColumnWidth(list_, c);
        if (now != needs[c] && (needs[c] > now) == wider) ListView_SetColumnWidth(list_, c, needs[c]);
    }
}

std::wstring Grid::spoken(int i, int column) const {
    auto& r = rows_[i];
    if (column > 0) return column <= (int)r.cells.size() ? r.cells[column - 1].text + (r.cells[column - 1].second.empty() ? L"" : L" " + r.cells[column - 1].second) : L"";
    auto text = r.before + r.text + (r.after.empty() ? L"" : L" " + r.after);
    if (r.tick >= 0) text += r.tick ? L", ticked" : L", not ticked";
    if (r.fixed) text += L", cannot be chosen";
    if (r.open >= 0) text += r.open ? L", expanded" : L", collapsed";
    const wchar_t* const dots[] = {L"", L", waiting", L", running", L", done", L", failed"};
    return text + dots[(int)r.dot];
}

RECT Grid::nameRect(int row) const {
    RECT r{};
    ListView_GetItemRect(list_, row, &r, LVIR_BOUNDS);
    auto& it = rows_[row];
    const int end = r.left + ListView_GetColumnWidth(list_, 0);
    r.left += px(it.indent + (it.open >= 0 ? 30 : 0) + (it.tick >= 0 ? 25 : 0) + (it.dot != Dot::None ? 34 : 0) + (it.icon != Icon::None ? 28 : 0));
    r.right = end;
    return r;
}

void Grid::draw(const DRAWITEMSTRUCT& d) const {
    if (d.itemID >= rows_.size()) return;
    auto& it = rows_[d.itemID];
    const HDC dc = d.hDC;
    const auto font = fontsOf(dpi_).text;
    const bool focus = GetFocus() == list_, plain = !headHeight(), chosen = d.itemState & ODS_SELECTED && (!plain || focus), over = !plain && hover_ == (int)d.itemID;
    RECT all = d.rcItem;
    FillRect(dc, &all, brushOf(chosen ? look::hot : over ? look::rowHot : look::card));
    if (plain && d.itemID) {
        RECT edge{all.left, all.top, all.right, all.top + 1};
        FillRect(dc, &edge, brushOf(look::thin));
    }
    auto color = [&](Tone t) { return (chosen || over) && !dark() ? look::mainInk : colorOf(t); };
    const int middle = (all.top + all.bottom) / 2 - (it.part >= 0 ? px(4) : 0);
    SetTextColor(dc, color(Tone::Ink));
    int x = all.left + px(it.indent);
    if (it.open >= 0) {
        drawIcon(dc, it.open ? Icon::Down : Icon::Right, x + px(3), middle - px(8), px(16));
        x += px(30);
    }
    if (it.tick >= 0) {
        RECT box{x, middle - px(8), x + px(17), middle + px(9)};
        drawTick(dc, box, it.tick, it.fixed, over, dpi_);
        x += px(25);
    }
    if (it.dot != Dot::None) {
        const COLORREF colors[] = {0, look::wait, look::accent, look::go, look::bad};
        RECT dot{x, middle - px(8), x + px(15), middle + px(7)};
        if (!dark() && (it.dot == Dot::Done || it.dot == Dot::Failed)) drawIcon(dc, it.dot == Dot::Done ? Icon::Tick : Icon::Close, x, middle - px(8), px(15));      // there the colors are the same
        else drawBox(dc, dot, !dark() && it.dot == Dot::Waiting ? look::card : colors[(int)it.dot], colors[(int)it.dot], px(8));
        x += px(34);
    }
    if (it.icon != Icon::None) {
        drawIcon(dc, it.icon, x, middle - px(10), px(20));
        x += px(28);
    }
    const bool whole = std::ranges::all_of(it.cells, [](auto& c) { return c.text.empty(); });
    RECT r = all;
    r.left = x;
    r.right = whole ? all.right - px(kPad) : all.left + ListView_GetColumnWidth(list_, 0) - px(kPad);
    if (it.part >= 0) r.bottom -= px(8);
    const int tail = plain && !it.cells.empty() ? textWidth(font, it.cells[0].text) + px(3) : 0;
    if (plain) r.right = all.right - px(14) - (tail ? tail + px(kPad) : 0);       // without a head there are no columns to keep to
    write(dc, font, it.before, r, color(Tone::Mute));
    r.left += textWidth(font, it.before);
    write(dc, font, it.text, r, color(it.tone));
    r.left += textWidth(font, it.text) + px(8);
    write(dc, font, it.after, r, color(Tone::Mute));
    int left = all.left + ListView_GetColumnWidth(list_, 0);
    if (plain && tail) write(dc, font, it.cells[0].text, {all.right - px(14) - tail, r.top, all.right - px(14), r.bottom}, color(it.cells[0].tone), DT_VCENTER | DT_SINGLELINE | DT_RIGHT);
    else for (size_t c = 1; c < columns_.size() && c <= it.cells.size(); c++) {
        RECT cell{left + px(kPad), r.top, left + ListView_GetColumnWidth(list_, (int)c) - px(kPad), r.bottom};
        auto& of = it.cells[c - 1];
        if (of.mark != Mark::None) drawMark(dc, of.mark, cell, color(Tone::Ink), dpi_);
        else if (of.part >= 0) drawBar(dc, font, of, cell, dpi_);
        else write(dc, font, of.text, cell, color(of.tone), DT_VCENTER | DT_SINGLELINE | (columns_[c].right ? DT_RIGHT : DT_LEFT));
        left = cell.right + px(kPad);
    }
    if (it.part >= 0) {
        RECT bar{x, all.bottom - px(12), all.right - px(14), all.bottom - px(7)};
        drawBox(dc, bar, look::track, look::track, px(3));
        bar.right = bar.left + MulDiv(bar.right - bar.left, it.part, 1000);
        drawBox(dc, bar, look::accent, look::accent, px(3));
    }
    if (focus && d.itemState & ODS_FOCUS && !(d.itemState & ODS_NOFOCUSRECT)) FrameRect(dc, &all, brushOf(chosen && !dark() ? look::mainInk : look::accent));
}

void Grid::drawHead(NMCUSTOMDRAW& d) const {
    const int c = (int)d.dwItemSpec;
    RECT r = d.rc;
    FillRect(d.hdc, &r, brushOf(look::card));
    if (c < 0 || c >= (int)columns_.size()) return;
    InflateRect(&r, -px(kPad), 0);
    if (!c) r.left = px(12);
    write(d.hdc, fontsOf(dpi_).text, columns_[c].name, r, look::mute, DT_VCENTER | DT_SINGLELINE | (columns_[c].right ? DT_RIGHT : DT_LEFT));
}

LRESULT Grid::notify(NMHDR& n) {
    auto at = [&](int i) { return i >= 0 && i < (int)rows_.size(); };
    switch (n.code) {
    case NM_CUSTOMDRAW: {
        auto& d = (NMCUSTOMDRAW&)n;
        if (d.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYPOSTPAINT;
        RECT r, last{};
        GetClientRect(list_, &r);
        if (!rows_.empty()) ListView_GetItemRect(list_, (int)rows_.size() - 1, &last, LVIR_BOUNDS), r.top = last.bottom;
        if (d.dwDrawStage == CDDS_POSTPAINT && r.top < r.bottom && !rows_.empty()) FillRect(d.hdc, &r, brushOf(look::card));      // the theme draws lines between the columns there
        return CDRF_DODEFAULT;
    }
    case LVN_GETDISPINFOW: {
        auto& item = ((NMLVDISPINFOW&)n).item;
        if (item.mask & LVIF_TEXT && at(item.iItem)) wcsncpy_s(item.pszText, item.cchTextMax, spoken(item.iItem, item.iSubItem).c_str(), _TRUNCATE);
        return 0;
    }
    case LVN_GETINFOTIPW: {
        auto& tip = (NMLVGETINFOTIPW&)n;
        if (at(tip.iItem)) wcsncpy_s(tip.pszText, tip.cchTextMax, (rows_[tip.iItem].tip.empty() ? rows_[tip.iItem].before + rows_[tip.iItem].text : rows_[tip.iItem].tip).c_str(), _TRUNCATE);
        return 0;
    }
    case LVN_ITEMCHANGED: {
        auto& c = (NMLISTVIEW&)n;
        if (!setting_ && c.uChanged & LVIF_STATE && (c.uNewState ^ c.uOldState) & LVIS_SELECTED && onSelect) onSelect(selected());
        return 0;
    }
    case NM_CLICK: {
        auto& c = (NMITEMACTIVATE&)n;
        LVHITTESTINFO hit{c.ptAction};
        ListView_SubItemHitTest(list_, &hit);
        if (!at(hit.iItem)) return 0;
        RECT r{};
        ListView_GetItemRect(list_, hit.iItem, &r, LVIR_BOUNDS);
        auto& it = rows_[hit.iItem];
        const int x = dipOf(c.ptAction.x - r.left, dpi_) - it.indent;
        if (it.open >= 0 && x >= -4 && x < 26) { if (onOpen) onOpen(hit.iItem); }
        else if (it.tick >= 0 && !it.fixed && onTick) onTick(hit.iItem);
        return 0;
    }
    case NM_DBLCLK: {
        auto& c = (NMITEMACTIVATE&)n;
        RECT r{};
        if (!at(c.iItem) || !onActivate) return 0;
        ListView_GetItemRect(list_, c.iItem, &r, LVIR_BOUNDS);
        auto& it = rows_[c.iItem];
        if (it.open < 0 || dipOf(c.ptAction.x - r.left, dpi_) - it.indent >= 26) onActivate(c.iItem);
        else if (onOpen) onOpen(c.iItem);                 // two quick clicks on the arrow
        return 0;
    }
    case LVN_KEYDOWN: {
        const int key = ((NMLVKEYDOWN&)n).wVKey, i = selected();
        if (!at(i)) return 0;
        auto& it = rows_[i];
        if (key == VK_SPACE && it.tick >= 0) { if (!it.fixed && onTick) onTick(i); }
        else if ((key == VK_LEFT && it.open == 1) || (key == VK_RIGHT && it.open == 0)) { if (onOpen) onOpen(i); }
        else if (onKey) onKey(key);
        return 0;
    }
    }
    return 0;
}

void Grid::menuAt(int row, POINT& p) const {
    RECT r = nameRect(row);
    p = {r.left, r.bottom};
    ClientToScreen(list_, &p);
}

void Grid::rename(int row, const std::wstring& text, std::function<void(const std::wstring&)> done) {
    endRename(false);
    auto edit = CreateWindowExW(0, WC_EDITW, text.c_str(), WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0, list_, nullptr, nullptr, nullptr);
    if (!edit) return;
    renamed_ = std::move(done);
    edit_ = edit;
    editText_ = rows_[row].text;
    editTip_ = rows_[row].tip;
    SendMessageW(edit, WM_SETFONT, (WPARAM)fontsOf(dpi_).text, FALSE);
    SetWindowSubclass(edit, safe<editProcedure>, 1, (DWORD_PTR)this);
    placeEdit();
    ShowWindow(edit, SW_SHOWNA);
    nameIt(edit, L"New name");
    SetFocus(edit);
    auto dot = text.rfind(L'.');
    SendMessageW(edit, EM_SETSEL, 0, dot == text.npos ? -1 : (LPARAM)dot);
}

// Rows that arrive move the row, and the field with it
void Grid::placeEdit() {
    const auto row = std::ranges::find_if(rows_, [&](auto& r) { return r.text == editText_ && r.tip == editTip_; });
    if (row == rows_.end()) return endRename(false);
    const int i = (int)(row - rows_.begin()), high = fontsOf(dpi_).height + px(8);
    ListView_EnsureVisible(list_, i, FALSE);
    RECT r = nameRect(i), area;
    GetClientRect(list_, &area);
    r.left -= px(4);
    const int wide = std::min<int>(std::max(px(320), textWidth(fontsOf(dpi_).text, editText_) + px(40)), area.right - px(4) - r.left);
    SetWindowPos(edit_, HWND_TOP, r.left, (r.top + r.bottom - high) / 2, wide, high, SWP_NOACTIVATE);
}

void Grid::endRename(bool take) {
    const auto edit = std::exchange(edit_, nullptr);      // before anything else: DestroyWindow takes the focus, which ends it too
    if (!edit) return;
    auto text = textOf(edit);
    auto done = std::move(renamed_);
    const bool back = GetFocus() == edit;
    DestroyWindow(edit);
    if (back) SetFocus(list_);
    if (take && done) done(text);
}

LRESULT CALLBACK Grid::editProcedure(HWND edit, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR p) {
    auto& self = *(Grid*)p;
    auto end = [&](bool take) { if (self.edit_ == edit) self.endRename(take); };
    if (m == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;
    if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) { end(w != VK_ESCAPE); return 0; }
    if (m == WM_KILLFOCUS) {                              // a message of this program, or another program in front: the name was not finished
        const auto main = GetAncestor(edit, GA_ROOT);
        DefSubclassProc(edit, m, w, l);
        end(IsWindowEnabled(main) && w && GetAncestor((HWND)w, GA_ROOT) == main);
        return 0;
    }
    if (m == WM_NCDESTROY) RemoveWindowSubclass(edit, safe<editProcedure>, 1);
    return DefSubclassProc(edit, m, w, l);
}

LRESULT CALLBACK Grid::listProcedure(HWND list, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR p) {
    auto& self = *(Grid*)p;
    auto hover = [&](int row) {
        if (row == self.hover_) return;
        const int old = std::exchange(self.hover_, row);
        for (int i : {old, row}) if (i >= 0) ListView_RedrawItems(list, i, i);
    };
    switch (m) {
    case WM_NOTIFY:
        if (auto& d = *(NMCUSTOMDRAW*)l; d.hdr.code == NM_CUSTOMDRAW && d.hdr.hwndFrom == ListView_GetHeader(list)) {       // the tool tips ask here too
            if (d.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            if (d.dwDrawStage == CDDS_ITEMPREPAINT) { self.drawHead(d); return CDRF_SKIPDEFAULT; }
            if (d.dwDrawStage == CDDS_POSTPAINT) {        // what is right of the last column
                RECT r, last{};
                GetClientRect(d.hdr.hwndFrom, &r);
                Header_GetItemRect(d.hdr.hwndFrom, Header_GetItemCount(d.hdr.hwndFrom) - 1, &last);
                r.left = last.right;
                if (r.left < r.right) FillRect(d.hdc, &r, brushOf(look::card));
            }
            return CDRF_DODEFAULT;
        }
        break;
    case WM_CTLCOLOREDIT: return controlColor((HDC)w, look::field, look::ink);
    case WM_GETDLGCODE:
        if (auto msg = (const MSG*)l; msg && msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN && self.onActivate) return DefSubclassProc(list, m, w, l) | DLGC_WANTMESSAGE;
        break;
    case WM_KEYDOWN:
        if (w == VK_RETURN && self.onActivate) {
            if (int i = self.selected(); i >= 0) self.onActivate(i);
            return 0;
        }
        // With nothing selected, the first arrow key selects where the focus is. Windows would go past it, and in a list of one row nothing could be selected
        if ((w == VK_UP || w == VK_DOWN || w == VK_HOME) && self.selected() < 0 && !self.rows_.empty()) {
            const int i = w == VK_HOME ? 0 : std::max(ListView_GetNextItem(list, -1, LVNI_FOCUSED), 0);
            ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, i, FALSE);
            return 0;
        }
        break;
    case WM_CHAR:
        if (w == VK_RETURN || w == VK_SPACE) return 0;    // it would beep, or look for a name
        break;
    case WM_SETFOCUS:                                     // so that the arrow keys have something to begin with
        if (!self.rows_.empty() && ListView_GetNextItem(list, -1, LVNI_FOCUSED) < 0) ListView_SetItemState(list, 0, LVIS_FOCUSED, LVIS_FOCUSED);
        break;
    case WM_MOUSEMOVE: {
        LVHITTESTINFO hit{{GET_X_LPARAM(l), GET_Y_LPARAM(l)}};
        ListView_SubItemHitTest(list, &hit);
        hover(hit.iItem);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, list};
        TrackMouseEvent(&t);
        break;
    }
    case WM_MOUSELEAVE: hover(-1); break;
    case WM_MOUSEWHEEL:
        if (!(GetWindowLongW(list, GWL_STYLE) & WS_VSCROLL)) return SendMessageW(GetParent(list), m, w, l);        // the page may have more
        [[fallthrough]];
    case WM_VSCROLL:
    case WM_HSCROLL:
        self.endRename(false);
        break;
    case WM_WINDOWPOSCHANGING:
        if (auto& to = *(const WINDOWPOS*)l; !(to.flags & SWP_NOSIZE)) self.scrollBack((int)self.rows_.size(), to.cy);
        break;
    case WM_SIZE: {
        auto r = DefSubclassProc(list, m, w, l);
        self.fit();
        // The bar that came while the columns were too wide stays when they fit again
        int sum = 0;
        for (int c = 0; c < (int)self.columns_.size(); c++) sum += ListView_GetColumnWidth(list, c);
        RECT area;
        GetClientRect(list, &area);
        if (sum <= area.right && GetWindowLongW(list, GWL_STYLE) & WS_HSCROLL) ShowScrollBar(list, SB_HORZ, FALSE);
        if (self.edit_) self.placeEdit();
        return r;
    }
    }
    return DefSubclassProc(list, m, w, l);
}

// ---------------------------------------------------------------- Panel

void Panel::child(HWND parent) {
    static const ATOM kind = [] {
        WNDCLASSW c{};
        c.lpfnWndProc = procedure;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.lpszClassName = L"ForgePanel";
        return RegisterClassW(&c);
    }();
    dpi_ = GetDpiForWindow(parent);
    window_ = CreateWindowExW(WS_EX_CONTROLPARENT, MAKEINTATOM(kind), L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), this);
    if (!window_) throw std::bad_alloc();
    darken(window_);
}

void Panel::use(HWND window, COLORREF* back) {
    window_ = window;
    back_ = back;
    dpi_ = GetDpiForWindow(window);
}

LRESULT CALLBACK Panel::procedure(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_NCCREATE) {
        SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)b)->lpCreateParams);
        ((Panel*)((CREATESTRUCTW*)b)->lpCreateParams)->window_ = w;
    }
    auto self = (Panel*)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (!self) return DefWindowProcW(w, m, a, b);
    LRESULT result = 0;
    try { if (self->handle(m, a, b, result)) return result; }
    catch (...) { MessageBeep(MB_ICONWARNING); return 0; }                     // none may get into Windows' code
    if (m == WM_COMMAND) return SendMessageW(GetParent(w), m, a, b);
    return DefWindowProcW(w, m, a, b);
}

Panel::Control& Panel::add(int id, const wchar_t* kind, const std::wstring& name, DWORD style, DWORD more) {
    auto window = CreateWindowExW(more, kind, name.c_str(), WS_CHILD | WS_CLIPSIBLINGS | style, 0, 0, 0, 0, window_, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    if (!window) throw std::bad_alloc();
    auto& c = controls_[id];
    c.panel = this;
    c.window = window;
    c.name = name;
    return c;
}

HWND Panel::button(int id, Kind kind, Icon icon, const std::wstring& name, const wchar_t* tip) {
    const DWORD type = kind == Kind::Check || kind == Kind::Switch ? BS_AUTOCHECKBOX : kind == Kind::Tile ? BS_AUTORADIOBUTTON : BS_PUSHBUTTON;
    auto& c = add(id, WC_BUTTONW, name, type | BS_NOTIFY | WS_TABSTOP);
    c.kind = kind;
    c.icon = icon;
    c.bare = tip && kind == Kind::Flat;
    SendMessageW(c.window, WM_SETFONT, (WPARAM)fontOf(c), FALSE);
    if (tip) {
        if (!tips_) {
            tips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, window_, nullptr, nullptr, nullptr);
            if (dark()) SetWindowTheme(tips_, L"DarkMode_Explorer", nullptr);
        }
        TTTOOLINFOW t{sizeof t, TTF_SUBCLASS | TTF_IDISHWND, window_, (UINT_PTR)c.window};
        t.lpszText = const_cast<wchar_t*>(tip);
        SendMessageW(tips_, TTM_ADDTOOLW, 0, (LPARAM)&t);
    }
    return c.window;
}

HWND Panel::label(int id, const std::wstring& text, Style style) {
    auto& c = add(id, WC_STATICW, text, SS_NOPREFIX);
    c.style = style;
    SetWindowSubclass(c.window, safe<controlProcedure>, 1, (DWORD_PTR)&c);
    return c.window;
}

HWND Panel::edit(int id, const std::wstring& name, const wchar_t* hint, DWORD style, Font font) {
    auto& c = add(id, WC_EDITW, L"", (style & ES_MULTILINE ? style : style | ES_AUTOHSCROLL) | WS_TABSTOP);
    c.name = name;
    c.style.font = font;
    if (style & ES_MULTILINE) darken(c.window);
    SetWindowSubclass(c.window, safe<controlProcedure>, 1, (DWORD_PTR)&c);
    SendMessageW(c.window, WM_SETFONT, (WPARAM)fontOf(c), FALSE);
    SendMessageW(c.window, EM_SETLIMITTEXT, 32000, 0);
    if (*hint) Edit_SetCueBannerText(c.window, hint);
    nameIt(c.window, name);
    return c.window;
}

HWND Panel::combo(int id, const std::wstring& name) {
    auto& c = add(id, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP);
    c.name = name;
    if (dark()) SetWindowTheme(c.window, L"DarkMode_CFD", nullptr);
    SendMessageW(c.window, WM_SETFONT, (WPARAM)fontOf(c), FALSE);
    SetWindowSubclass(c.window, safe<controlProcedure>, 1, (DWORD_PTR)&c);
    nameIt(c.window, name);
    return c.window;
}

Grid& Panel::grid(int id, const std::wstring& name, std::vector<GridColumn> columns, int rowHeight) {
    const bool head = columns[0].name != L"-";
    auto& c = add(id, WC_LISTVIEWW, name, LVS_REPORT | LVS_OWNERDATA | LVS_OWNERDRAWFIXED | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | (head ? 0 : LVS_NOCOLUMNHEADER) | WS_TABSTOP);
    c.grid = std::make_unique<Grid>();
    auto& g = *c.grid;
    g.list_ = c.window;
    g.columns_ = std::move(columns);
    g.rowHeight_ = rowHeight;
    ListView_SetExtendedListViewStyle(c.window, LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_FULLROWSELECT);
    darken(c.window);
    ListView_SetBkColor(c.window, look::card);
    int n = 0;
    for (auto& column : g.columns_) {
        std::wstring title = column.name == L"-" ? L"" : column.name;
        if (!n && title.empty()) title = L"Name";         // for a screen reader; not painted
        LVCOLUMNW lv{LVCF_TEXT | LVCF_FMT | LVCF_WIDTH, column.right ? LVCFMT_RIGHT : LVCFMT_LEFT, 50, title.data()};
        ListView_InsertColumn(c.window, n++, &lv);
    }
    if (auto header = ListView_GetHeader(c.window); header && head) {
        SetWindowLongW(header, GWL_STYLE, GetWindowLongW(header, GWL_STYLE) | HDS_NOSIZING);
        SetWindowSubclass(header, [](HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR p) -> LRESULT {
            auto r = DefSubclassProc(h, m, w, l);
            if (m == HDM_LAYOUT) {
                auto& at = *(HDLAYOUT*)l;
                at.pwpos->cy = ((Grid*)p)->px(36);
                at.prc->top = at.pwpos->y + at.pwpos->cy;
            }
            return r;
        }, 1, (DWORD_PTR)&g);
    }
    SetWindowSubclass(c.window, safe<Grid::listProcedure>, 1, (DWORD_PTR)&g);
    if (auto tips = ListView_GetToolTips(c.window); tips && dark()) SetWindowTheme(tips, L"DarkMode_Explorer", nullptr);
    g.setDpi(dpi_);
    nameIt(c.window, name);
    return g;
}

HFONT Panel::fontOf(const Control& c) const {
    auto& f = fontsOf(dpi_);
    const HFONT all[] = {f.text, f.fine, f.title, f.head, f.code};
    return all[(int)c.style.font];
}

void Panel::setDpi(UINT dpi) {
    dpi_ = dpi;
    for (auto& [id, c] : controls_) {
        if (c.grid) c.grid->setDpi(dpi);
        else SendMessageW(c.window, WM_SETFONT, (WPARAM)fontOf(c), FALSE);
    }
    arrange();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void Panel::recolor() {
    darken(window_);
    for (auto& [id, c] : controls_) {
        if (c.grid) {
            darken(c.window);
            ListView_SetBkColor(c.window, look::card);
        }
    }
    arrange();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

HWND Panel::item(int id) const { auto c = controls_.find(id); return c == controls_.end() ? nullptr : c->second.window; }
std::wstring Panel::text(int id) const { return textOf(item(id)); }
void Panel::text(int id, const std::wstring& t) { if (text(id) != t) SetWindowTextW(item(id), t.c_str()); }
void Panel::enable(int id, bool on) { if (!!IsWindowEnabled(item(id)) != on) EnableWindow(item(id), on); }

void Panel::tone(int id, Tone t) {
    auto& c = controls_.at(id);
    if (std::exchange(c.style.tone, t) != t) InvalidateRect(c.window, nullptr, FALSE);
}

void Panel::face(int id, Icon icon, const std::wstring& name, const std::wstring& tail, bool on) {
    auto& c = controls_.at(id);
    if (c.icon == icon && c.name == name && c.tail == tail && c.on == on) return;
    c.icon = icon, c.name = name, c.tail = tail, c.on = on;
    text(id, name + (tail.empty() ? L"" : L", " + tail) + (on && c.kind == Kind::Nav ? L", this page" : L""));
    InvalidateRect(c.window, nullptr, FALSE);
}

int Panel::width(int id) const {
    auto& c = controls_.at(id);
    const auto font = fontOf(c);
    wchar_t kind[16] = L"";
    GetClassNameW(c.window, kind, 16);
    if (!wcscmp(kind, WC_STATICW)) return dipOf(textWidth(font, textOf(c.window)), dpi_) + 2;
    const int name = dipOf(textWidth(font, c.name), dpi_), tail = c.tail.empty() ? 0 : dipOf(textWidth(font, c.tail), dpi_) + 5;
    if (c.kind == Kind::Check) return 25 + name + tail + 4;
    if (c.kind == Kind::Switch) return 50 + name + 4;
    return c.bare ? 42 : 22 + (c.icon == Icon::None ? 0 : 28) + name + tail;
}

int Panel::height(int id, int width) const {
    auto& c = controls_.at(id);
    return dipOf(textHeight(fontOf(c), textOf(c.window), px(width)), dpi_);
}

// ---- Placing

void Panel::arrange() {
    if (!window_ || !layout || std::exchange(arranging_, true)) return;
    struct End { bool& b; ~End() { b = false; } } end{arranging_};
    auto same = [](const Shape& a, const Shape& b) { return EqualRect(&a.r, &b.r) && a.fill == b.fill && a.border == b.border && a.icon == b.icon && a.corners == b.corners; };
    auto old = std::move(shapes_);
    for (int again = 0; again < 4; again++) {             // a scroll bar takes some of the width
        for (auto& [id, c] : controls_) c.placed = false;
        shapes_.clear();
        RECT r;
        GetClientRect(window_, &r);
        const int need = px(layout(dip(r.right), dip(r.bottom)));
        if (!(GetWindowLongW(window_, GWL_STYLE) & WS_CHILD)) break;           // only the pages scroll
        const int scroll = std::clamp(scroll_, 0, std::max(need - (int)r.bottom, 0));
        SCROLLINFO s{sizeof s, SIF_RANGE | SIF_PAGE | SIF_POS, 0, need - 1, (UINT)r.bottom, scroll};
        if (need <= r.bottom) s.nMax = 0, s.nPage = 1;
        SetScrollInfo(window_, SB_VERT, &s, TRUE);
        RECT now;
        GetClientRect(window_, &now);
        if (std::exchange(scroll_, scroll) == scroll && now.right == r.right) break;
    }
    for (auto& [id, c] : controls_) if (!c.placed && GetWindowLongW(c.window, GWL_STYLE) & WS_VISIBLE) ShowWindow(c.window, SW_HIDE);
    if (!std::ranges::equal(old, shapes_, same)) RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void Panel::put(int id, int x, int y, int w, int h) {
    auto& c = controls_.at(id);
    c.placed = true;
    RECT to = scaled(x, y, w, h), now;
    GetWindowRect(c.window, &now);
    MapWindowPoints(nullptr, window_, (POINT*)&now, 2);
    wchar_t kind[16] = L"";
    GetClassNameW(c.window, kind, 16);
    const bool combo = !wcscmp(kind, WC_COMBOBOXW);
    const bool seen = GetWindowLongW(c.window, GWL_STYLE) & WS_VISIBLE;
    if (seen && EqualRect(&to, &now)) return;
    SetWindowPos(c.window, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top + (combo ? px(300) : 0), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | (seen ? 0 : SWP_SHOWWINDOW));
    if (!combo) return;                                   // it sets its height itself, from that of its text, and anew each time it is moved
    GetWindowRect(c.window, &now);
    if (const int less = now.bottom - now.top - px(h)) SendMessageW(c.window, CB_SETITEMHEIGHT, (WPARAM)-1, SendMessageW(c.window, CB_GETITEMHEIGHT, (WPARAM)-1, 0) - less);
}

void Panel::field(int id, int x, int y, int w) {
    auto& c = controls_.at(id);
    Shape s{scaled(x, y, w, 36), look::field, look::line, px(6), kAllCorners};
    s.owner = c.window;
    shapes_.push_back(s);
    const int high = dipOf(fontsOf(dpi_).height, dpi_);
    put(id, x + 10, y + (36 - high) / 2, w - 20, high);
}

void Panel::box(int x, int y, int w, int h, COLORREF fill, int corners, int radius) { shapes_.push_back({scaled(x, y, w, h), fill, fill, px(radius), corners}); }
void Panel::box(int x, int y, int w, int h, COLORREF fill, COLORREF border, int radius) { shapes_.push_back({scaled(x, y, w, h), fill, border, px(radius), kAllCorners}); }
void Panel::icon(int x, int y, int size, Icon icon) { shapes_.push_back({scaled(x, y, size, size), 0, 0, 0, 0, icon}); }

int Panel::tab(int id, int x, int y) {
    const int w = width(id) + 24;
    box(x, y, w, 38, look::card, kTopLeft | kTopRight);
    put(id, x + 13, y + 8, w - 24, 22);
    return x + w;
}

void Panel::reveal(HWND control) {
    if (!control || GetParent(control) != window_) return;
    RECT r, area;
    GetWindowRect(control, &r);
    MapWindowPoints(nullptr, window_, (POINT*)&r, 2);
    GetClientRect(window_, &area);
    const int edge = px(12), up = r.top - edge, down = r.bottom + edge - area.bottom;
    const int to = up < 0 ? scroll_ + up : down > 0 ? scroll_ + std::min(down, up) : scroll_;
    if (to == scroll_) return;
    scroll_ = std::max(to, 0);
    arrange();
}

// ---- Painting

COLORREF Panel::behind(HWND w) const {
    RECT r;
    GetWindowRect(w, &r);
    MapWindowPoints(nullptr, window_, (POINT*)&r, 2);
    const POINT middle{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    for (auto s = shapes_.rbegin(); s != shapes_.rend(); ++s) if (s->icon == Icon::None && PtInRect(&s->r, middle)) return s->fill;
    return *back_;
}

void Panel::paint() {
    Buffered b(window_);
    FillRect(b.dc, &b.area, brushOf(*back_));
    for (auto& s : shapes_) {
        RECT seen;
        if (!IntersectRect(&seen, &s.r, &b.p.rcPaint)) continue;
        SetTextColor(b.dc, look::ink);
        if (s.icon != Icon::None) drawIcon(b.dc, s.icon, s.r.left, s.r.top, s.r.right - s.r.left);
        else drawBox(b.dc, s.r, s.fill, s.owner && GetFocus() == s.owner ? look::accent : s.border, s.radius, s.corners);
    }
    if (paintMore) paintMore(b.dc);
}

void Panel::drawButton(const NMCUSTOMDRAW& d, Control& c) {
    const bool off = !IsWindowEnabled(c.window), down = d.uItemState & CDIS_SELECTED, hot = !off && (d.uItemState & CDIS_HOT || down), on = c.on || Button_GetCheck(c.window) == BST_CHECKED;
    const auto font = fontOf(c);
    const HDC dc = d.hdc;
    RECT r = d.rc;
    FillRect(dc, &r, brushOf(behind(c.window)));
    auto ink = off ? look::off : colorOf(c.style.tone);
    auto gray = off ? look::off : look::mute;
    int x = r.left + px(11);
    const int middle = (r.top + r.bottom) / 2;
    auto back = [&](COLORREF fill, COLORREF border) {
        drawBox(dc, r, fill, border, px(6));
        if (!dark() && (fill == look::hot)) ink = gray = look::mainInk;        // the color of what is selected, in this theme
    };
    switch (c.kind) {
    case Kind::Check: case Kind::Switch: {
        const bool round = c.kind == Kind::Switch;
        RECT box{r.left + px(2), middle - px(round ? 11 : 8), r.left + px(2) + px(round ? 42 : 17), middle + px(round ? 11 : 9)};
        if (!round) drawTick(dc, box, on, off, hot, dpi_);
        else {
            drawBox(dc, box, on ? look::accent : hot ? look::rowHot : look::hot, on ? look::accent : look::mute, px(11));
            RECT knob{box.left + px(on ? 24 : 4), box.top + px(4), 0, 0};
            knob.right = knob.left + px(14), knob.bottom = knob.top + px(14);
            const auto color = on ? dark() ? RGB(12, 42, 58) : look::mainInk : look::ink;
            drawBox(dc, knob, color, color, px(7));
        }
        x = box.right + px(8);
        break;
    }
    case Kind::Tile: {
        back(on ? look::chosen : hot ? look::hot : look::card, on ? look::accent : look::card);
        SetTextColor(dc, ink);
        RECT text{r.left, middle + px(6), r.right, r.bottom};
        drawIcon(dc, c.icon, (r.left + r.right) / 2 - px(15), middle - px(28), px(30), off);
        write(dc, font, c.name, text, ink, DT_CENTER | DT_SINGLELINE);
        break;
    }
    case Kind::Main: back(off ? dark() ? RGB(51, 51, 51) : look::back : hot ? look::mainHot : look::main, off ? look::line : hot ? look::mainHot : look::main); if (!off) ink = look::mainInk; break;
    case Kind::Second: back(hot ? look::hot : look::second, dark() ? hot ? look::hot : look::second : look::line); break;
    case Kind::Nav:
        if (on || hot) back(look::hot, look::hot);
        if (on) {
            RECT mark{r.left, r.top + px(9), r.left + px(3), r.bottom - px(9)};
            drawBox(dc, mark, dark() ? look::accent : look::mainInk, dark() ? look::accent : look::mainInk, px(2));
        }
        x = r.left + px(10);
        break;
    default: if (hot) back(look::hot, look::hot);
    }
    if (c.kind != Kind::Tile) {
        SetTextColor(dc, ink);
        const int width = r.right - r.left, size = px(20);
        const bool centered = c.kind == Kind::Main || c.kind == Kind::Second, narrow = c.kind == Kind::Nav && width < px(60);
        if (c.bare) drawIcon(dc, c.icon, (r.left + r.right - size) / 2, middle - size / 2, size, off);
        else {
            const int all = textWidth(font, c.name) + (c.icon == Icon::None ? 0 : px(28));
            if (centered) x = std::max(x, (int)(r.left + r.right - all) / 2);
            if (c.icon != Icon::None) {
                drawIcon(dc, c.icon, x, middle - size / 2, size, off);
                x += px(28);
            }
            RECT text{x, r.top, r.right - px(c.kind == Kind::Check || c.kind == Kind::Switch ? 0 : 8), r.bottom};
            if (!narrow) {
                write(dc, font, c.name, text, ink);
                if (c.kind != Kind::Nav) text.left += textWidth(font, c.name) + px(5);
                write(dc, font, c.tail, text, gray, DT_VCENTER | DT_SINGLELINE | (c.kind == Kind::Nav ? DT_RIGHT : DT_LEFT));
            }
        }
    }
    if (!showsFocus(c.window)) return;
    RECT f = r;
    for (int i = 0; i < std::max(px(2), 1); i++, InflateRect(&f, -1, -1)) FrameRect(dc, &f, brushOf(look::ink));
}

void Panel::drawLabel(Control& c) {
    Buffered b(c.window);
    FillRect(b.dc, &b.area, brushOf(behind(c.window)));
    write(b.dc, fontOf(c), textOf(c.window), b.area, colorOf(c.style.tone), c.style.align | (c.style.wrap ? DT_WORDBREAK | DT_EDITCONTROL : DT_SINGLELINE | DT_VCENTER));
}

void Panel::drawCombo(Control& c) {
    Buffered b(c.window);
    FillRect(b.dc, &b.area, brushOf(behind(c.window)));
    const bool off = !IsWindowEnabled(c.window), focus = GetFocus() == c.window;
    drawBox(b.dc, b.area, look::field, focus ? look::accent : look::line, px(6));
    RECT r = b.area;
    SetTextColor(b.dc, off ? look::off : look::ink);
    drawIcon(b.dc, Icon::Down, r.right - px(26), (r.bottom - px(16)) / 2, px(16), off);
    r.left += px(10), r.right -= px(32);
    write(b.dc, fontOf(c), textOf(c.window), r, off ? look::off : look::ink);
}

LRESULT CALLBACK Panel::controlProcedure(HWND window, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR p) {
    auto& c = *(Control*)p;
    wchar_t kind[16] = L"";
    GetClassNameW(window, kind, 16);
    const bool label = !wcscmp(kind, WC_STATICW), combo = !wcscmp(kind, WC_COMBOBOXW);
    if (label) {
        if (m == WM_PAINT) { c.panel->drawLabel(c); return 0; }
        if (m == WM_ERASEBKGND) return 1;
        if (m == WM_SETTEXT) {                            // without the painting that a label does at once
            auto r = DefWindowProcW(window, m, w, l);
            InvalidateRect(window, nullptr, FALSE);
            return r;
        }
    }
    else if (combo) {
        if (m == WM_PAINT) { c.panel->drawCombo(c); return 0; }
        if (m == WM_ERASEBKGND) return 1;
        if (m == WM_MOUSEWHEEL && !ComboBox_GetDroppedState(window)) return SendMessageW(GetParent(window), m, w, l);      // someone wants to scroll, not to choose
        if (m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_ENABLE || m == CB_SETCURSEL || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP || m == WM_KEYDOWN || m == WM_MOUSEMOVE || m == WM_MOUSELEAVE || m == CB_SHOWDROPDOWN) {
            auto r = DefSubclassProc(window, m, w, l);
            InvalidateRect(window, nullptr, FALSE);       // it has painted some of itself
            return r;
        }
    }
    else {
        const auto style = GetWindowLongW(window, GWL_STYLE);
        if (m == WM_GETDLGCODE && style & ES_MULTILINE) return (DefSubclassProc(window, m, w, l) & ~(DLGC_WANTALLKEYS | DLGC_WANTTAB)) | DLGC_WANTARROWS;       // Enter and Escape are for the window
        if (m == WM_MOUSEWHEEL && !(style & ES_MULTILINE)) return SendMessageW(GetParent(window), m, w, l);
        wchar_t cue[128] = L"";
        auto r = DefSubclassProc(window, m, w, l);
        if (m == WM_SETFONT) SendMessageW(window, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);      // the box around it has them
        // Windows writes the hint too dark to read
        if (m == WM_PAINT && !GetWindowTextLengthW(window) && GetFocus() != window && Edit_GetCueBannerText(window, cue, 128) && *cue) {
            RECT area;
            GetClientRect(window, &area);
            HDC dc = GetDC(window);
            FillRect(dc, &area, brushOf(c.panel->behind(window)));
            write(dc, c.panel->fontOf(c), cue, area, look::mute);
            ReleaseDC(window, dc);
        }
        return r;
    }
    return DefSubclassProc(window, m, w, l);
}

// ---- Messages

bool Panel::handle(UINT m, WPARAM w, LPARAM l, LRESULT& result) {
    auto of = [&](HWND window) -> Control* {
        for (auto& [id, c] : controls_) if (c.window == window) return &c;
        return nullptr;
    };
    result = 0;
    switch (m) {
    case WM_ERASEBKGND: result = 1; return true;
    case WM_PAINT: paint(); return true;
    case WM_SIZE: if (w != SIZE_MINIMIZED) arrange(); return false;
    case WM_CTLCOLORLISTBOX: result = controlColor((HDC)w, look::field, look::ink); return true;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: result = controlColor((HDC)w, behind((HWND)l), IsWindowEnabled((HWND)l) && !(m == WM_CTLCOLORSTATIC && of((HWND)l) && of((HWND)l)->style.tone == Tone::Off) ? look::ink : look::off); return true;
    case WM_DRAWITEM:
        if (auto c = of(((DRAWITEMSTRUCT*)l)->hwndItem); c && c->grid) { c->grid->draw(*(DRAWITEMSTRUCT*)l); result = TRUE; return true; }
        return false;
    case WM_NOTIFY: {
        auto& n = *(NMHDR*)l;
        auto c = of(n.hwndFrom);
        if (!c) return false;
        if (c->grid) { result = c->grid->notify(n); return true; }
        if (n.code != NM_CUSTOMDRAW) return false;
        result = CDRF_DODEFAULT;
        if (auto& d = (NMCUSTOMDRAW&)n; d.dwDrawStage == CDDS_PREPAINT) drawButton(d, *c), result = CDRF_SKIPDEFAULT;
        return true;
    }
    case WM_CONTEXTMENU: {
        auto c = of((HWND)w);
        if (!c || !c->grid || !c->grid->onMenu) return false;
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        const int row = c->grid->selected();
        if (row < 0) return true;
        if (p.x == -1 && p.y == -1) c->grid->menuAt(row, p);
        c->grid->onMenu(row, p);
        return true;
    }
    case WM_COMMAND:
        if (HIWORD(w) == EN_SETFOCUS || HIWORD(w) == EN_KILLFOCUS) for (auto& s : shapes_) if (s.owner && s.owner == (HWND)l) InvalidateRect(window_, &s.r, FALSE);
        return false;
    case WM_LBUTTONDOWN: {
        const POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        for (auto& s : shapes_) if (s.owner && PtInRect(&s.r, p)) SetFocus(s.owner);
        return false;
    }
    case WM_VSCROLL:
    case WM_MOUSEWHEEL: {
        SCROLLINFO s{sizeof s, SIF_ALL};
        if (!(GetWindowLongW(window_, GWL_STYLE) & WS_VSCROLL) || !GetScrollInfo(window_, SB_VERT, &s)) return false;
        int to = scroll_;
        if (m == WM_MOUSEWHEEL) to -= MulDiv(GET_WHEEL_DELTA_WPARAM(w), px(110), WHEEL_DELTA);
        else switch (LOWORD(w)) {
        case SB_LINEUP: to -= px(36); break;
        case SB_LINEDOWN: to += px(36); break;
        case SB_PAGEUP: to -= s.nPage; break;
        case SB_PAGEDOWN: to += s.nPage; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: to = s.nTrackPos; break;
        case SB_TOP: to = 0; break;
        case SB_BOTTOM: to = s.nMax; break;
        }
        to = std::clamp(to, 0, std::max(s.nMax - (int)s.nPage + 1, 0));
        if (std::exchange(scroll_, to) != to) arrange();
        return true;
    }
    }
    return false;
}

}
