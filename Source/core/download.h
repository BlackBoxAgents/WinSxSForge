#pragma once
#include "catalog.h"

namespace forge {

std::wstring checkedUrl(std::wstring_view url);           // https URL on an allowed host, else Error
bool hasRightHash(const std::wstring& path, const CatalogFile&, Progress&);   // Error if the entry has no hash
bool isSameTransfer(const std::wstring& jobUrl, const std::wstring& jobTarget, const std::wstring& url, const std::wstring& target);   // URL exact, path without case
bool existingFileIsGood(const std::wstring& target, const CatalogFile&, Progress&);   // a damaged file is logged and deleted (Error if it cannot be), then false
inline constexpr wchar_t kTryingAgain[] = L"Waiting to try again";                  // what download calls the step after a passing error: no connection, or a server that is busy
std::wstring download(const CatalogFile&, const std::wstring& dir, Progress&);   // full path of the checked file

}
