// The look: colors, fonts, icons and shapes. With a high contrast theme of Windows the colors are those of that theme
#pragma once
#include <string>
#include <windows.h>

namespace forge {

namespace look {                                          // set by readTheme()
extern COLORREF back, side, bar, card, hot, rowHot, line, thin, ink, mute, off, accent, go, bad, field, main, mainHot, mainInk, second, chosen, sheet, sheetLine, good, wrong, warnInk, goodInk, track, wait;
}

void readTheme();                                         // at the start, and when the user has changed the theme of Windows
bool dark();                                              // false with a high contrast theme
void darkMenus();                                         // once, before the first window
void darken(HWND);                                        // the frame of a window, or the scroll bars of a control
HBRUSH brushOf(COLORREF);                                 // kept until the program ends

enum class Tone { Ink, Mute, Off, Warn, Good, Bad, Main };
COLORREF colorOf(Tone);

struct Fonts { HFONT text, fine, title, head, code; int height; };                             // height: of a line of text
const Fonts& fontsOf(UINT dpi);                           // kept until the program ends
int textWidth(HFONT, const std::wstring&);
int textHeight(HFONT, const std::wstring&, int width);    // wrapped

enum class Icon { None, Logo, Home, Updates, Go, Copy, Folder, Disc, Wim, File, Download, Rename, Bin, Forget, Refresh, Expand, Collapse, Load, Find, Menu, Close, Warning, Info, Side, Settings, Share, Usb, Down, Right, Tick, List, All, Empty, Shield, Past, Add, Minimize, Maximize, Restore, Quit };
void drawIcon(HDC, Icon, int x, int y, int size, bool off = false);
HBITMAP iconBitmap(Icon, int size);                       // with transparency, for a menu. The caller deletes it

enum Corners { kTopLeft = 1, kTopRight = 2, kBottomRight = 4, kBottomLeft = 8, kAllCorners = 15 };
void drawBox(HDC, const RECT&, COLORREF fill, COLORREF border, int radius, int corners = kAllCorners);

}
