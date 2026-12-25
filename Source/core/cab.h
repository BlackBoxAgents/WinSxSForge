#pragma once
#include <functional>
#include <string>
#include <vector>
#include "util.h"

namespace forge {

// Extracts the files of one CAB below dir and returns their names (as in the CAB, with \). wanted = nullptr takes all.
// A name that would leave dir, a damaged CAB or one split over several files is an Error naming the CAB.
std::vector<std::wstring> extractCab(const std::wstring& cab, const std::wstring& dir, const std::function<bool(const std::wstring&)>& wanted = nullptr);

}
