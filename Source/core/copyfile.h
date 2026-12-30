// Copying a big file so that it is either whole under its name or not there
#pragma once
#include <functional>
#include <string>
#include "util.h"

namespace forge {

std::wstring fileSystemOf(const std::wstring& dir);       // "NTFS", "FAT32", "exFAT"; "" if unknown
// Who may change files there by its rights on the disk: "Everyone and Guests"; "" if none of them, or if it cannot be told.
// For network shares (\\...) or when includeUsers is true, also checks Authenticated Users and Users.
// dir need not exist: then it is the folder above it that counts. The rights of a share itself cannot be seen from another PC
std::wstring whoMayChange(const std::wstring& dir, bool includeUsers = false);
std::string copyProblem(const std::wstring& fileSystem, uint64_t bytes, uint64_t free);   // "" if it fits, else why not
// Deletes what a crash or a drive that was pulled left there, of any name: several GB each. One that is being written stays, as it cannot be deleted
void dropLeftWims(const std::wstring& dir);
// Into dir, under the same name: written beside it, compared with the original, then renamed. Replaces an existing one, if it may. still: throws Error if dir is not the same place any more, and then nothing there is touched. Returns the path of the copy
std::wstring copyChecked(const std::wstring& file, const std::wstring& dir, Progress&, bool replace = true, const std::function<void()>& still = {});

}
