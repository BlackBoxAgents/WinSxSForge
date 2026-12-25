// Real controls of Windows, painted in the look of theme.h, and the panel that they stand on. All measures are for 96 dpi
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>
#include <commctrl.h>
#include "theme.h"

namespace forge {

// ---- A list with an indented first column, over a list view ----
enum class Mark { None, None_, Question, Good, Bad, Tick };                    // None_: a gray one
struct GridCell {
    std::wstring text; Tone tone = Tone::Ink;
    Mark mark = Mark::None;                               // drawn in the place of the text, which a screen reader still says
    int part = -1; std::wstring second; bool failed = false;                   // part: of 1000, for a bar with text at its left and second at its right
    bool operator==(const GridCell&) const = default;
};
enum class Dot { None, Waiting, Running, Done, Failed };
struct GridRow {
    std::wstring text, before, after;                     // of the first column; before and after in gray
    std::vector<GridCell> cells;                          // of the others
    int indent = 12; Icon icon = Icon::None; Tone tone = Tone::Ink; Dot dot = Dot::None;
    int open = -1, tick = -1;                             // -1: has none, 0: closed, not ticked, 1: open, ticked
    bool fixed = false;                                   // its tick cannot be changed
    int part = -1;                                        // of 1000, for a bar
    std::wstring tip;
    bool operator==(const GridRow&) const = default;
};
struct GridColumn { std::wstring name; bool right = false; int most = 0, least = 0; };           // how wide it can be; 0 for what it needs. least of the first: in a narrow window

class Grid {
public:
    void set(std::vector<GridRow>);                       // paints only what differs
    void select(int row);                                 // -1 for none. Does not call selected
    int selected() const;
    void rename(int row, const std::wstring& text, std::function<void(const std::wstring&)> done);             // an edit field on the row. done: after Enter, or when the user goes elsewhere
    void menuAt(int row, POINT& screen) const;            // where a menu for the keyboard belongs
    const std::vector<GridRow>& rows() const { return rows_; }
    HWND window() const { return list_; }
    int rowHeight() const { return rowHeight_; }
    int headHeight() const { return columns_.empty() || columns_[0].name == L"-" ? 0 : 36; }
    int fullHeight() const { return headHeight() + rowHeight_ * (int)rows_.size(); }

    std::function<void(int row)> onSelect, onActivate, onOpen, onTick, onKey;                                  // onActivate: Enter or a double click. onKey: of the keyboard, for the selected row
    std::function<void(int row, POINT screen)> onMenu;

private:
    friend class Panel;
    LRESULT notify(NMHDR&);
    void draw(const DRAWITEMSTRUCT&) const;
    void drawHead(NMCUSTOMDRAW&) const;
    void fit();                                           // the columns
    void scrollBack(int rows, int height);                // as far as so many rows in so much height need it
    void setDpi(UINT);
    RECT nameRect(int row) const;                         // of the text in the first column
    std::wstring spoken(int row, int column) const;
    static LRESULT CALLBACK listProcedure(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK editProcedure(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void endRename(bool take);
    void placeEdit();                                     // on its row, wherever that is now
    int px(int n) const { return MulDiv(n, dpi_, 96); }

    HWND list_ = nullptr, edit_ = nullptr;
    UINT dpi_ = 96;
    int rowHeight_ = 36, hover_ = -1, fitted_ = 0;
    bool setting_ = false;
    std::vector<GridRow> rows_;
    std::vector<GridColumn> columns_;
    std::function<void(const std::wstring&)> renamed_;
    std::wstring editText_, editTip_;                     // of the row that is renamed
};

// ---- The other controls ----
enum class Kind { Flat, Nav, Main, Second, Tile, Check, Switch };
enum class Font { Text, Small, Title, Head, Code };
struct Style { Tone tone = Tone::Ink; Font font = Font::Text; bool wrap = false; int align = DT_LEFT; };       // of a label

class Panel {
public:
    Panel() = default;
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;
    void child(HWND parent);                              // makes a window of its own for it. Else use() one
    void use(HWND window, COLORREF* back);
    HWND window() const { return window_; }
    UINT dpi() const { return dpi_; }
    void setDpi(UINT);
    void recolor();                                       // after readTheme()

    // Making. The name is what a screen reader says
    HWND button(int id, Kind, Icon, const std::wstring& name, const wchar_t* tip = nullptr);                   // with a tip, only the icon is shown
    HWND label(int id, const std::wstring& text, Style = {});
    HWND edit(int id, const std::wstring& name, const wchar_t* hint = L"", DWORD style = 0, Font font = Font::Text);
    HWND combo(int id, const std::wstring& name);
    Grid& grid(int id, const std::wstring& name, std::vector<GridColumn>, int rowHeight = 36);

    // Showing
    HWND item(int id) const;                              // nullptr if there is none
    void text(int id, const std::wstring&);               // only if it differs, so that nothing flickers
    std::wstring text(int id) const;
    void tone(int id, Tone);
    void face(int id, Icon, const std::wstring& name, const std::wstring& tail = L"", bool on = false);        // tail: gray, after the name. on: this page, this target
    void enable(int id, bool);
    int width(int id) const;                              // that a button or a label needs
    int height(int id, int width) const;                  // that a label needs

    // Placing. arrange() calls layout, which places all that is to be seen; the rest is hidden. It returns the height that it needs
    std::function<int(int width, int height)> layout;
    void arrange();
    void put(int id, int x, int y, int w, int h);
    void field(int id, int x, int y, int w);              // an edit field with its border, 36 high
    void box(int x, int y, int w, int h, COLORREF fill, int corners = kAllCorners, int radius = 8);
    void box(int x, int y, int w, int h, COLORREF fill, COLORREF border, int radius = 8);
    void icon(int x, int y, int size, Icon);
    int tab(int id, int x, int y);                        // a label that looks like the tab of the box below it, 38 high; returns where it ends
    void reveal(HWND control);                            // scrolls to it
    int px(int n) const { return MulDiv(n, dpi_, 96); }
    int dip(int n) const { return MulDiv(n, 96, dpi_); }

    // What the window or the dialog that it is in gets. true if that was all, with the answer in result
    bool handle(UINT, WPARAM, LPARAM, LRESULT& result);
    std::function<void(HDC)> paintMore;

private:
    struct Control { Panel* panel; HWND window; Kind kind = Kind::Flat; Icon icon = Icon::None; std::wstring name, tail; bool on = false, bare = false, placed = false; Style style; std::unique_ptr<Grid> grid; HFONT font = nullptr; };
    struct Shape { RECT r; COLORREF fill, border; int radius, corners; Icon icon = Icon::None; HWND owner = nullptr; };
    Control& add(int id, const wchar_t* kind, const std::wstring& name, DWORD style, DWORD more = 0);
    HFONT fontOf(const Control&) const;
    COLORREF behind(HWND) const;                          // the color that it stands on
    void drawButton(const NMCUSTOMDRAW&, Control&);
    void drawLabel(Control&);
    void drawCombo(Control&);
    void paint();
    RECT scaled(int x, int y, int w, int h) const { return {px(x), px(y) - scroll_, px(x + w), px(y + h) - scroll_}; }
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK controlProcedure(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

    HWND window_ = nullptr, tips_ = nullptr;
    COLORREF* back_ = &look::back;
    UINT dpi_ = 96;
    int scroll_ = 0;                                      // in pixels
    bool arranging_ = false;
    std::map<int, Control> controls_;
    std::vector<Shape> shapes_;
};

std::wstring textOf(HWND);

}
