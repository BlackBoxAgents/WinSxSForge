// Copying a big file so that it is either whole under its name or not there
#pragma once
#include <string>
#include "util.h"

namespace forge {

std::wstring fileSystemOf(const std::wstring& dir);       // "NTFS", "FAT32", "exFAT"; "" if unknown
// Who of Everyone, Guests and Anonymous may change files there by its rights on the disk: "Everyone and Guests"; "" if none of them, or if it cannot be told.
// dir need not exist: then it is the folder above it that counts. The rights of a share itself cannot be seen from another PC
std::wstring whoMayChange(const std::wstring& dir);
std::string copyProblem(const std::wstring& fileSystem, uint64_t bytes, uint64_t free);   // "" if it fits, else why not
// Into dir, under the same name: written beside it, compared with the original, then renamed. Replaces an existing one, if it may. Returns the path of the copy
std::wstring copyChecked(const std::wstring& file, const std::wstring& dir, Progress&, bool replace = true);

}
