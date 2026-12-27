// Windows image files as the user has them: ISO, WIM, ESD, SWM
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "iso.h"
#include "util.h"
#include "wim.h"

namespace forge {

struct NotWindows : Error { using Error::Error; };        // the text says what it seems to be

struct Edition { int index = 0; std::wstring id, name, arch, language; uint32_t build = 0, spBuild = 0; std::wstring version; };   // id "Professional", name "Windows 11 Pro", arch "x64". version: what Windows itself says, "" where the build tells it: use versionOf()
struct ImageFile {
    std::wstring path, inside;                            // inside: "install.wim", or "install.swm (3 parts)"
    bool iso = false; uint64_t size = 0; int64_t written = 0;                  // size: of all parts. written: as FILETIME
    std::vector<Edition> editions;                        // at least one; without boot, WinPE, WinRE and setup images
};
ImageFile readImageFile(const std::wstring& path, Progress&);                  // only reads. Throws NotWindows, or Error if it cannot be read
std::vector<std::wstring> imagesUnder(const std::wstring& dir, Progress&);    // by extension, with subfolders; of a split WIM the first part. What cannot be read is a warning
bool isImageName(const std::wstring& path);               // by extension

std::wstring displayVersion(uint32_t build);              // 26200 -> "25H2", 19045 -> "22H2"; "" if unknown
std::wstring windowsName(uint32_t build);                 // "Windows 11", "Windows 10", or "Older Windows" below 10240
std::wstring shortEdition(const Edition&);                // for names: "Pro", "Enterprise", "Home"
std::wstring versionOf(const Edition&);                   // "23H2"; "" if unknown
std::vector<std::wstring> catalogVersionsOf(const Edition&);                   // whose updates in the catalog are for it: all versions of Windows 10 have the same ones
std::wstring updatesFolder(const Edition&);               // "11.26100.x64": its Windows, its family and its kind of PC. Of the downloads, and of the temporary WinSxS
bool withoutUpdates(const Edition&);                      // the first release, such as 26100.1
std::wstring whyNotLoadable(const Edition&);              // "" if it can be loaded, else a short text for the user

class OpenImage {                                         // keeps an ISO mounted while its WIM is open
public:
    OpenImage(const std::wstring& path, Progress&);
    Wim& wim() { return *wim_; }
private:
    std::optional<MountedIso> iso_;
    std::unique_ptr<Wim> wim_;
};

}
