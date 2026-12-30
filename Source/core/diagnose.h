// Offline diagnosis of a failed DISM/CBS repair log against a WinSxSForge WIM (read-only, no admin rights)
#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "util.h"

namespace forge {

struct LogFinding {
    std::wstring component, file;                         // WinSxS folder identity, optional member file name
    bool inWim = false;                                   // manifest or payload folder/file present in the WIM
    bool netfx3 = false;                                  // belongs to .NET Framework 3.5 (often missing unless ISO sources\sxs is added)
};

struct LogCheck {
    std::wstring wimInfo;                                 // description of the WIM, if made by WinSxSForge
    std::vector<LogFinding> components;
    std::vector<std::wstring> hints;                      // error codes and actionable observations from the log
};

LogCheck parseRepairLog(std::string_view raw);            // supports UTF-8/ASCII and UTF-16LE CBS.log / DISM.log
LogCheck checkRepairLog(const std::wstring& wimPath, const std::wstring& logPath, Progress&);
std::wstring formatLogCheck(const LogCheck&);

}
