#pragma once
#include <string>

namespace forge {

// For tests only, whose updates are fakes: forge_tests and forge_cli -AllowUnsigned set it. The window program never does, and there is no setting for it
extern bool allowUnsigned;

// An update file that is open: until this goes, nobody can change, replace or delete the file
class HeldFile {
public:
    explicit HeldFile(const std::wstring& path);          // throws Error
    ~HeldFile();
    HeldFile(const HeldFile&) = delete;
    HeldFile& operator=(const HeldFile&) = delete;
    // Throws Error unless Microsoft signed it and it was not changed since. Reads all of it, and nothing from the internet
    void requireMicrosoft() const;
    // Read the file only by this: the path from outside can lead somewhere else by now, if a link is in it. Throws Error if Windows does not tell it
    std::wstring realPath() const;
private:
    std::wstring path_;
    void* file_;
};

}
