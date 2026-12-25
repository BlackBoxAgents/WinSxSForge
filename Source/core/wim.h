#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "util.h"

struct WIMStruct;                                         // wimlib.h

namespace forge {

void loadWimlib();                                        // loads Tools\libwim-15.dll; throws Error if it is missing. Before any wimlib_ call

struct WimImage { int index; std::wstring edition, arch; uint32_t build, spBuild; std::wstring language, installation; };   // installation: "Client", "Server", "WindowsPE"
struct WimEntry { std::wstring path; bool directory; uint64_t size; int64_t written; };     // path starts with '\'. written: as FILETIME

// Writes a WIM that holds the folder dir at the place inside of image 1, compressed so that DISM can read it. On disk when it returns
void captureWim(const std::wstring& file, const std::wstring& dir, const std::wstring& inside, const std::wstring& name, const std::wstring& description, Progress&);

class Wim {
public:
    Wim(const std::wstring& file, Progress&);
    ~Wim();
    Wim(const Wim&) = delete;
    Wim& operator=(const Wim&) = delete;
    const std::vector<std::wstring>& files() const { return files_; }          // more than one if it is split: install.swm, install2.swm, ...
    std::wstring guid() const;                             // "0x" + 32 hex, as wimlib-imagex prints it
    std::vector<WimImage> images() const;
    std::vector<WimEntry> list(int image, const std::wstring& path) const;      // everything below path, not path itself
    std::wstring name(int image) const;                    // "" if it has none
    std::wstring description(int image) const;
    void verify();                                         // reads all data; throws Error if some of it is damaged
    // Writes a WIM that holds the same, without the paths gone, and with what is added: {file or folder on the disk, its path in the image}.
    // Data that is in this one already is copied as it is. This one is not changed
    void writeChanged(const std::wstring& file, int image, const std::vector<std::wstring>& gone, const std::vector<std::pair<std::wstring, std::wstring>>& added, const std::wstring& description);
    void extract(int image, const std::vector<std::wstring>& paths, const std::wstring& target);
private:
    void openParts();
    WIMStruct* wim_ = nullptr;
    std::vector<std::wstring> files_;
    Progress& progress_;
};

}
