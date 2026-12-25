#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace forge {

struct Error : std::runtime_error { using runtime_error::runtime_error; };   // UTF-8, shown to the user
struct Cancelled {};
struct InTheWay : Error { using Error::Error; };          // another program has a file open: trying again later can help
struct Progress {
    std::function<void(const std::wstring&)> log, warn;
    std::function<void(const std::wstring& what, uint64_t done, uint64_t total)> step;
    std::atomic<bool> cancel{false};
    std::map<std::wstring, uint64_t> addedBytes;          // of each load, by id and build: builds.csv has them only as rounded GB
    std::function<void(const std::wstring&)> debug;       // only for debug mode: not shown in the window
    void check() const;                                   // throws Cancelled
};

std::wstring wide(std::string_view);
std::string utf8(std::wstring_view);
// Names compare without case, as Windows does; both fold each character the same way, so hash and equality agree
struct NoCaseHash { size_t operator()(const std::wstring&) const; };
struct NoCaseEqual { bool operator()(const std::wstring&, const std::wstring&) const; };
std::wstring joinPath(std::wstring_view dir, std::wstring_view name);   // no doubled \ after a drive root
std::string errorText(const char* what, const std::wstring& path, unsigned long windowsError);
std::wstring longPath(std::wstring_view);                 // \\?\ or \\?\UNC\, unchanged if already long
std::wstring toolPath(const wchar_t* file);               // Tools\file beside the program
bool isSafeRelative(std::wstring_view);                   // false for "", "..", drive, leading slash, ':' or a zero character anywhere
std::string sha256File(const std::wstring&, const Progress* = nullptr);   // upper-case hex
std::string sha256(std::span<const uint8_t>);
std::string sha1File(const std::wstring&, const Progress* = nullptr);
std::string base64ToHex(std::string_view);                // "" if not valid
bool present(const std::wstring& path);                   // throws Error if Windows cannot tell
bool isLink(const std::wstring& path);                    // a junction or symbolic link; false if there is nothing
// One rename. Tries again for some seconds while a file is in use. Returns the Windows error, 0 if done
// The programs that have one of these files open, or a file in one of these folders: "Notepad, Microsoft Defender". "" if none is found, such as on a PC that reads a share
std::wstring usedBy(const std::vector<std::wstring>& paths);
unsigned long moveFile(const std::wstring& from, const std::wstring& to, unsigned long flags = 0, int seconds = 2);
inline constexpr const wchar_t* kPart = L".forge-tmp";    // after the name of a file until it is complete. Not .tmp: that could be a file of the user
bool isInUse(unsigned long windowsError);                 // also "access denied": the answer to renaming a folder with an open file in it
void requireReplaceable(const std::wstring& file);        // throws Error if it is there and cannot be replaced now: ask before the long work
std::vector<uint8_t> readFile(const std::wstring&);
void writeFile(const std::wstring&, std::span<const uint8_t>);
void writeFlushed(const std::wstring&, std::string_view);  // on disk when it returns: for the few files that a power cut must not leave half written
std::string withChecksum(std::string lines);              // adds a line with the SHA-256 of all before it
std::optional<std::string_view> checkedLines(std::string_view);         // the lines before that one; empty if it is missing or wrong
void requireSpace(const std::wstring& dir, uint64_t needed);   // throws Error with both sizes if the drive of dir has less free
std::wstring volumeOf(const std::wstring& dir);             // "C:\", "\\server\share\" or the folder a disk is mounted in; dir itself if unknown
std::string diskFullText(const std::wstring& dir, unsigned long windowsError, uint64_t fullBelow = 1 << 20);   // "" unless that error or the free space proves the disk of dir is full
std::string firstBytes(const std::wstring&);              // up to 4 bytes: tells what kind of file it is
bool isCompressed(const std::wstring&);                   // script Test-Compressed, lines 57-62
extern void (*faultPoint)(const wchar_t* name);            // tests only; does nothing by default

}
