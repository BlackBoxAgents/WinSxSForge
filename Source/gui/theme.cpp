#include "theme.h"
#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <vector>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include "resource.h"

namespace forge {

namespace look {
COLORREF back, side, bar, card, hot, rowHot, line, thin, ink, mute, off, accent, go, bad, field, main, mainHot, mainInk, second, chosen, sheet, sheetLine, good, wrong, warnInk, goodInk, track, wait;
}

namespace {

bool contrast = false;

Gdiplus::Color solid(COLORREF c) { return {255, GetRValue(c), GetGValue(c), GetBValue(c)}; }

void needGdiplus() {                                      // until the program ends
    static const bool started = [] { ULONG_PTR token; Gdiplus::GdiplusStartupInput in; return Gdiplus::GdiplusStartup(&token, &in, nullptr) == Gdiplus::Ok; }();
    (void)started;
}

struct ScreenDc { HDC dc = GetDC(nullptr); ~ScreenDc() { ReleaseDC(nullptr, dc); } };

bool hasFont(const wchar_t* name) {
    ScreenDc screen;
    LOGFONTW f{};
    f.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(f.lfFaceName, name);
    bool found = false;
    EnumFontFamiliesExW(screen.dc, &f, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) { *(bool*)p = true; return 0; }, (LPARAM)&found, 0);
    return found;
}

struct Layer { wchar_t glyph; float size; COLORREF color; float x = 0, y = 0; };               // x, y: moved by that part of the size
constexpr COLORREF kPlain = CLR_INVALID;                  // the color of text

std::vector<Layer> layersOf(Icon icon) {
    constexpr COLORREF blue = RGB(76, 156, 240), green = RGB(53, 181, 140), white = RGB(255, 255, 255), gray = RGB(187, 187, 187);
    switch (icon) {
    case Icon::Home: return {{0xEA8A, 1, RGB(90, 169, 255)}};
    case Icon::Updates: return {{0xE91F, 1, RGB(42, 165, 224)}, {0xE895, .58f, white}};
    case Icon::Go: return {{0xE91F, 1, RGB(46, 158, 120)}, {0xF5B0, .5f, white, .02f}};
    case Icon::Copy: return {{0xE73B, .74f, RGB(122, 140, 255), -.13f, -.12f}, {0xE73B, .74f, RGB(169, 181, 255), .13f, .12f}};
    case Icon::Folder: return {{0xE8D5, 1, RGB(245, 180, 49)}};
    case Icon::Disc: return {{0xE91F, 1, RGB(73, 168, 245)}, {0xE91F, .32f, RGB(31, 31, 31)}};
    case Icon::Wim: return {{0xF158, 1, RGB(227, 154, 45)}};
    case Icon::File: return {{0xE729, 1, blue}, {0xE710, .5f, white, 0, .14f}};
    case Icon::Download: return {{0xEBD3, 1.05f, RGB(63, 160, 232)}};
    case Icon::Rename: return {{0xE8AC, 1, RGB(116, 137, 255)}};
    case Icon::Bin: return {{0xE74D, 1, RGB(239, 91, 103)}};
    case Icon::Forget: return {{0xED1A, 1, RGB(168, 132, 243)}};
    case Icon::Refresh: return {{0xE895, 1, green}};
    case Icon::Expand: return {{0xE70E, .62f, blue, 0, -.22f}, {0xE70D, .62f, blue, 0, .22f}};
    case Icon::Collapse: return {{0xE70D, .62f, blue, 0, -.22f}, {0xE70E, .62f, blue, 0, .22f}};
    case Icon::Load: return {{0xE8B5, 1, green}};
    case Icon::Find: return {{0xE721, .9f, gray}};
    case Icon::Menu: return {{0xE700, .9f, kPlain}};
    case Icon::Close: return {{0xE711, .8f, kPlain}};
    case Icon::Warning: return {{0xE814, 1, RGB(255, 196, 0)}};
    case Icon::Info: return {{0xF167, 1, RGB(47, 134, 214)}};
    case Icon::Side: return {{0xE90C, 1, blue}};
    case Icon::Settings: return {{0xE713, 1, gray}};
    case Icon::Share: return {{0xE8CE, 1, blue}};
    case Icon::Usb: return {{0xE88E, 1, green}};
    case Icon::Down: return {{0xE70D, .7f, kPlain}};
    case Icon::Right: return {{0xE76C, .7f, kPlain}};
    case Icon::Tick: return {{0xE73E, 1, kPlain}};
    case Icon::List: return {{0xE9D5, 1, green}};
    case Icon::All: return {{0xE73A, 1, blue}};
    case Icon::Empty: return {{0xE739, 1, blue}};
    case Icon::Shield: return {{0xEA18, 1, green}};
    case Icon::Past: return {{0xE81C, 1, RGB(245, 180, 49)}};
    case Icon::Add: return {{0xECC8, 1, kPlain}};
    case Icon::Minimize: return {{0xE921, 1, kPlain}};
    case Icon::Maximize: return {{0xE922, 1, kPlain}};
    case Icon::Restore: return {{0xE923, 1, kPlain}};
    case Icon::Quit: return {{0xE8BB, 1, kPlain}};
    default: return {};
    }
}

void paintIcon(Gdiplus::Graphics& g, Icon icon, float x, float y, float size, bool faded, COLORREF plain) {
    static const std::wstring name = hasFont(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    format.SetFormatFlags(format.GetFormatFlags() | Gdiplus::StringFormatFlagsNoClip | Gdiplus::StringFormatFlagsNoWrap);
    auto layers = layersOf(icon);
    if (contrast && layers.size() == 2 && layers[0].glyph != layers[1].glyph && layers[1].color == RGB(255, 255, 255)) layers.erase(layers.begin());     // of one color, only the sign on it can be seen
    for (auto& l : layers) {
        auto c = faded ? &l != &layers[0] && l.glyph != layers[0].glyph ? look::side : look::off : contrast || l.color == kPlain ? plain : l.color;
        Gdiplus::SolidBrush brush(solid(c));
        Gdiplus::Font font(name.c_str(), size * l.size, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        g.DrawString(&l.glyph, 1, &font, {x + size * l.x - size / 2, y + size * l.y - size / 2, size * 2, size * 2}, &format, &brush);
    }
}

}

void readTheme() {
    HIGHCONTRASTW c{sizeof c};
    contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof c, &c, 0) && (c.dwFlags & HCF_HIGHCONTRASTON);
    using namespace look;
    if (contrast) {
        back = side = bar = card = field = sheet = second = good = wrong = GetSysColor(COLOR_WINDOW);
        ink = mute = line = thin = sheetLine = warnInk = goodInk = bad = wait = go = GetSysColor(COLOR_WINDOWTEXT);
        off = track = GetSysColor(COLOR_GRAYTEXT);
        hot = rowHot = chosen = main = mainHot = accent = GetSysColor(COLOR_HIGHLIGHT);
        mainInk = GetSysColor(COLOR_HIGHLIGHTTEXT);
        return;
    }
    back = RGB(28, 28, 28), side = RGB(36, 36, 36), bar = RGB(26, 26, 26), card = RGB(43, 43, 43), hot = RGB(58, 58, 58), rowHot = RGB(50, 50, 50), line = RGB(61, 61, 61), thin = RGB(52, 52, 52);
    ink = mainInk = RGB(243, 243, 243), mute = RGB(168, 168, 168), off = RGB(112, 112, 112), accent = RGB(76, 180, 240), go = RGB(46, 158, 120), bad = RGB(239, 107, 115), field = RGB(31, 31, 31);
    main = RGB(10, 120, 200), mainHot = RGB(23, 136, 218), second = RGB(54, 54, 54), chosen = RGB(34, 57, 74), sheet = RGB(38, 38, 38), sheetLine = RGB(59, 126, 163);
    good = RGB(31, 61, 51), wrong = RGB(74, 38, 40), warnInk = RGB(255, 207, 112), goodInk = RGB(111, 211, 174), track = RGB(68, 68, 68), wait = RGB(85, 85, 85);
}

bool dark() { return !contrast; }

void darkMenus() {
    if (!dark()) return;
    // Windows has no documented way to make menus dark. SetPreferredAppMode(ForceDark); without it they are light
    if (auto m = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        if (auto mode = (int(WINAPI*)(int))GetProcAddress(m, MAKEINTRESOURCEA(135))) mode(2);
}

void darken(HWND w) {
    BOOL on = dark();
    if (GetWindowLongW(w, GWL_STYLE) & WS_CHILD) SetWindowTheme(w, on ? L"DarkMode_Explorer" : nullptr, nullptr);
    else DwmSetWindowAttribute(w, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
}

HBRUSH brushOf(COLORREF color) {
    static std::map<COLORREF, HBRUSH> all;
    auto& b = all[color];
    if (!b) b = CreateSolidBrush(color);
    return b;
}

COLORREF colorOf(Tone t) {
    switch (t) {
    case Tone::Mute: return look::mute;
    case Tone::Off: return look::off;
    case Tone::Warn: return look::warnInk;
    case Tone::Good: return look::goodInk;
    case Tone::Bad: return look::bad;
    case Tone::Main: return look::mainInk;
    default: return look::ink;
    }
}

const Fonts& fontsOf(UINT dpi) {
    static std::map<UINT, Fonts> all;
    auto [at, isNew] = all.try_emplace(dpi);
    if (isNew) {
        static const std::wstring name = hasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
        auto make = [&](int size, int weight, const wchar_t* face) { return CreateFontW(-MulDiv(size, dpi, 96), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face); };
        at->second = {make(15, FW_NORMAL, name.c_str()), make(13, FW_NORMAL, name.c_str()), make(19, FW_SEMIBOLD, name.c_str()), make(16, FW_SEMIBOLD, name.c_str()), make(13, FW_NORMAL, L"Consolas"), 0};
        at->second.height = textHeight(at->second.text, L"X", 1000);
    }
    return at->second;
}

int textWidth(HFONT font, const std::wstring& text) {
    static const HDC dc = [] {
        ScreenDc screen;
        auto memory = CreateCompatibleDC(screen.dc);
        SelectObject(memory, CreateCompatibleBitmap(screen.dc, 1, 1));
        return memory;
    }();
    RECT r{};                                             // with DrawText and a bitmap with colors, as for the painting: else the letters are a little narrower
    SelectObject(dc, font);
    if (!text.empty()) DrawTextW(dc, text.c_str(), (int)text.size(), &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    return r.right;
}

int textHeight(HFONT font, const std::wstring& text, int width) {
    ScreenDc screen;
    RECT r{0, 0, std::max(width, 1), 0};
    auto old = SelectObject(screen.dc, font);
    if (!text.empty()) DrawTextW(screen.dc, text.c_str(), (int)text.size(), &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    SelectObject(screen.dc, old);
    return r.bottom;
}

void drawIcon(HDC dc, Icon icon, int x, int y, int size, bool faded) {
    if (icon == Icon::None) return;
    if (icon == Icon::Logo) {
        static std::map<int, HICON> logos;
        auto& logo = logos[size];
        if (!logo) logo = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, 0);
        DrawIconEx(dc, x, y, logo, size, size, 0, nullptr, DI_NORMAL);
        return;
    }
    needGdiplus();
    Gdiplus::Graphics g(dc);
    paintIcon(g, icon, (float)x, (float)y, (float)size, faded, GetTextColor(dc));
}

HBITMAP iconBitmap(Icon icon, int size) {
    needGdiplus();
    Gdiplus::Bitmap b(size, size, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&b);
        paintIcon(g, icon, 0, 0, (float)size, false, contrast ? GetSysColor(COLOR_MENUTEXT) : look::ink);
    }
    HBITMAP h = nullptr;
    b.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &h);
    return h;
}

void drawBox(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int radius, int corners) {
    needGdiplus();
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(border == fill ? Gdiplus::PixelOffsetModeHalf : Gdiplus::PixelOffsetModeNone);
    const float x = (float)r.left, y = (float)r.top, edge = border == fill ? 0.f : 1.f, w = r.right - r.left - edge, h = r.bottom - r.top - edge;
    const float d = std::min({radius * 2.f, w, h});
    if (w <= 0 || h <= 0) return;
    Gdiplus::GraphicsPath path;
    auto corner = [&](int which, float cx, float cy, float ax, float ay, float angle) {
        if (corners & which && d >= 1) path.AddArc(ax, ay, d, d, angle, 90);
        else path.AddLine(cx, cy, cx, cy);
    };
    corner(kTopLeft, x, y, x, y, 180);
    corner(kTopRight, x + w, y, x + w - d, y, 270);
    corner(kBottomRight, x + w, y + h, x + w - d, y + h - d, 0);
    corner(kBottomLeft, x, y + h, x, y + h - d, 90);
    path.CloseFigure();
    Gdiplus::SolidBrush brush(solid(fill));
    g.FillPath(&brush, &path);
    if (border == fill) return;
    Gdiplus::Pen pen(solid(border), 1);
    g.DrawPath(&pen, &path);
}

}
