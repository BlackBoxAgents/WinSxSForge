#include "iso.h"
#include "util.h"
#include <windows.h>
#include <initguid.h>
#include <virtdisk.h>

namespace forge {

MountedIso::MountedIso(const std::wstring& iso) {
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_ISO, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    DWORD error = OpenVirtualDisk(&type, longPath(iso).c_str(), VIRTUAL_DISK_ACCESS_READ, OPEN_VIRTUAL_DISK_FLAG_NONE, nullptr, &disk_);
    if (error) throw Error(errorText("Cannot open", iso, error));
    // No drive letter: a visible drive can be ejected from Explorer halfway through the copy.
    // No permanent lifetime: Windows unmounts it when the handle closes, even if the program crashes.
    error = AttachVirtualDisk(disk_, nullptr, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER, 0, nullptr, nullptr);
    wchar_t path[MAX_PATH];
    ULONG size = sizeof path;
    if (!error) error = GetVirtualDiskPhysicalPath(disk_, &size, path);
    if (error) {
        CloseHandle(disk_);
        throw Error(errorText("Cannot mount", iso, error));
    }
    device_ = path;                                       // \\.\CDROM1: files can be read below it, no volume or drive letter needed
}

MountedIso::~MountedIso() { CloseHandle(disk_); }

bool MountedIso::has(const wchar_t* path) const { return GetFileAttributesW((device_ + path).c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring MountedIso::installImage() const {
    for (auto name : {L"\\sources\\install.wim", L"\\sources\\install.esd", L"\\sources\\install.swm"}) if (has(name)) return device_ + name;
    throw Error("No sources\\install.wim inside");
}

std::wstring MountedIso::sxsDir() const { return has(L"\\sources\\sxs") ? device_ + L"\\sources\\sxs" : L""; }

}
