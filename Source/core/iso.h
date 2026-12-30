#pragma once
#include <string>

namespace forge {

class MountedIso {                                         // read-only, without a drive letter; unmounts when destroyed
public:
    explicit MountedIso(const std::wstring& iso);
    ~MountedIso();
    MountedIso(const MountedIso&) = delete;
    MountedIso& operator=(const MountedIso&) = delete;
    bool has(const wchar_t* path) const;                   // L"\\sources\\boot.wim"
    std::wstring installImage() const;                     // a \\.\ path: pass it to Wim as it is
    std::wstring sxsDir() const;                           // \\.\CDROMx\sources\sxs if present, else ""
private:
    void* disk_ = nullptr;
    std::wstring device_;
};

}
