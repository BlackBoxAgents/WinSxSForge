// The text file beside a WIM that tells people which patches are in it
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "util.h"

namespace forge {

struct WimList {
    std::wstring id, sha256, image, edition, build, made, program;             // id: Wim::guid(), sha256: hex of the WIM (empty if made later). made: "2026-12-22 12:24"
    std::vector<std::wstring> updates, left;              // one line for each, in the order in which they were loaded; and what was left out
    bool later = false;                                   // from what the WIM says of itself, which is less
};
std::optional<WimList> listFrom(const std::wstring& description);              // of madeOf(). Empty if it is another text
std::string listText(const WimList&, const std::wstring& wim);
std::wstring groupLeftOut(const std::vector<std::wstring>& components);        // "0 Core OS, 14 IIS, 3 Other"; "" if empty
std::wstring listPath(const std::wstring& wim);           // the same name with .txt
std::optional<std::wstring> listedWim(const std::wstring& file);               // the id in a list of this program. Empty if there is none, or it is a file of somebody else. Throws Error if it cannot be read
void writeList(const std::wstring& file, const std::string& text);             // either the old or the new one is there, whatever happens. Throws Error also if a file of somebody else is there

}
