// Folders that other users of the PC may change: deleting them safely, and keeping those of the program to its user
#pragma once
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include "util.h"

namespace forge {

struct CloseHandleOf { void operator()(void* h) const; };
using KeptHandle = std::unique_ptr<void, CloseHandleOf>;
std::vector<uint8_t> thisUser();                          // its SID. Empty if Windows does not tell

extern bool posixDelete;                                  // tests only: false deletes as on FAT, exFAT and some servers, where a name stays until the last handle is closed

// A folder that is held open. What is in it is reached through its handle and not by its path, so a link that somebody puts in the way meanwhile leads nowhere
class HeldFolder {
public:
    static inline std::chrono::milliseconds retryFor{10000};                   // how long deleting one thing is tried again, as another program can have it open for a moment; tests shorten it
    // While it is held, it and the folders above it cannot be renamed. Throws Error if it cannot be opened. most: how long that is tried again, for those that delete it
    explicit HeldFolder(const std::wstring& path, std::chrono::milliseconds most = {}, const Progress* = nullptr);
    explicit operator bool() const { return (bool)handle_; }                   // false: there is none, or it is a file or a link
    HeldFolder in(const std::wstring& name) const;        // a folder in it
    std::vector<std::wstring> names() const;
    void remove(const std::wstring& name, const Progress* = nullptr, std::chrono::milliseconds most = retryFor) const;              // with all in it. Of a link only the link. Nothing there is no error. With Progress, it can be cancelled while it waits
    void remove(std::chrono::milliseconds most = retryFor);                    // the folder itself, with what has come into it since
    std::wstring realPath() const;                        // without any links
private:
    HeldFolder(KeptHandle h, std::wstring path) : handle_(std::move(h)), path_(std::move(path)) {}
    KeptHandle handle_;
    std::wstring path_;                                   // for messages
};

inline constexpr const wchar_t* kRights = L"Setting the rights";               // the step of guardFolder
// For a folder of the program's own at the top of a disk, where Windows lets every user of the PC change files. Makes it, or repairs it once:
// after that only this user, administrators and Windows may change what is in it, and all users may read. Rights that somebody has set on purpose stay.
// While the result is held, it cannot be moved away. Throws Error if it is not to be used: it is another user's, a link above it leads there, or this one may not write there.
// Warns of what another user may still change. If the rights cannot be set, that is only in the log. A Cancel is safe: the next call goes on
KeptHandle guardFolder(const std::wstring& dir, Progress&);

}
