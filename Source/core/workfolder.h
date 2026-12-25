#pragma once
#include <string>

namespace forge {

class WorkFolder {                                        // %TEMP%\WinSxSForge_<pid>, gone when destroyed
public:
    std::wstring path;
    // beside: one of its own, with a number after the name, that can be there while a load works in the other
    explicit WorkFolder(bool beside = false);
    ~WorkFolder();
    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;
};

}
