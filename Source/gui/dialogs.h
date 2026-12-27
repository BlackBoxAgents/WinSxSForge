// The dialogs in the look of the window, those of Windows for files, and what the shell does: Explorer, the Recycle Bin
#pragma once
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>
#include "controls.h"
#include "jobs.h"

namespace forge {

class Sheet {                                             // a dialog with a head of its own
public:
    Sheet(HWND owner, std::wstring title, int width = 560);
    virtual ~Sheet() = default;
    Sheet(const Sheet&) = delete;
    Sheet& operator=(const Sheet&) = delete;
    int run();                                            // what end() got

protected:
    virtual void make() = 0;                              // the controls, in the order of the Tab key
    virtual int arrange(int x, int y, int w) = 0;         // returns where it ends
    virtual void command(int id, int code) = 0;           // not for IDCANCEL, which ends it
    virtual void tick() {}                                // of a timer
    virtual bool mayClose() { return true; }              // asked for IDCANCEL
    virtual HWND focus() { return nullptr; }
    void end(int result) { EndDialog(window_, result); }
    void resize(bool place = false, const RECT* to = nullptr);                  // after its height may have changed. to: where Windows wants it, on a screen with another scale
    int room() const;                                     // how high the window can be on its screen
    int footer(int x, int y, int w, std::initializer_list<int> buttons);       // from the right; returns what is left

    static constexpr int kHead = 52, kTitle = 899;
    HWND owner_, window_ = nullptr;
    std::wstring title_;
    int full_, width_;                                    // width_: full_, or what the screen has
    Panel panel_;

private:
    bool scaling_ = false;
    HMONITOR screen_ = nullptr;                           // that its size is made for. nullptr: it is not placed yet
    static INT_PTR CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    INT_PTR created(HWND);
};

struct Say { std::wstring title, text, more, list; Icon icon = Icon::Warning; std::vector<std::pair<int, std::wstring>> buttons{{IDOK, L"OK"}}; int main = IDOK; };     // more: gray, below the text. list: in a box that scrolls
int show(HWND owner, const Say&);                         // the button, or IDCANCEL
void showText(HWND owner, const std::wstring& main, const std::wstring& more, bool good);
Answer askUser(HWND owner, const Question&, bool list = false);                // Enter chooses No, or Retry. list: more is a list, not a sentence
bool offerCatalog(HWND owner, const std::wstring& text);  // true: the user wants the catalog website
std::wstring pickFolder(HWND owner, const wchar_t* title, const std::wstring& start);                                  // "" if cancelled
std::vector<std::wstring> pickFiles(HWND owner, const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, bool several);       // none if cancelled
std::wstring pickSave(HWND owner, const wchar_t* title, const std::wstring& name);         // a zip file; "" if cancelled

// For a worker thread. A file that is too large for the Recycle Bin, or on a disk without one: Windows asks whether it may be deleted for good. false: it was. Throws Cancelled if it stays.
// orStay: without a Recycle Bin it stays, and nobody is asked
bool toRecycleBin(HWND owner, const std::wstring& file, bool orStay = false);
bool showInExplorer(const std::wstring& path);            // its folder, with it selected

}
