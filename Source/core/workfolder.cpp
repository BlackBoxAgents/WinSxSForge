#include "workfolder.h"
#include "source.h"
#include "util.h"
#include <windows.h>
#include <filesystem>

namespace fs = std::filesystem;

namespace forge {

namespace {

const std::wstring kName = L"WinSxSForge_";

std::wstring tempDir() {
    std::error_code ec;
    auto dir = fs::temp_directory_path(ec);
    if (ec) throw Error("The folder for temporary files (TEMP) cannot be used (Windows error " + std::to_string(ec.value()) + ")");
    return dir.wstring();
}

bool isRunning(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return GetLastError() != ERROR_INVALID_PARAMETER;       // any other error: it exists, but is not ours to open
    bool running = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return running;
}

// A killed load can leave 5 GB there. One with our own number is old too, if a load begins: this program runs one at a time
void clearOld(bool beside) {
    std::error_code ec;
    for (fs::directory_iterator it(longPath(tempDir()), ec), end; !ec && it != end; it.increment(ec)) {
        auto name = it->path().filename().wstring();
        if (!name.starts_with(kName)) continue;
        wchar_t* rest;
        DWORD pid = wcstoul(name.c_str() + kName.size(), &rest, 10), attributes = GetFileAttributesW(it->path().c_str());
        auto own = kName + std::to_wstring(pid);
        bool numbered = *rest == L'_' && name == own + L"_" + std::to_wstring(wcstoul(rest + 1, nullptr, 10));
        if ((name != own && !numbered) || (pid == GetCurrentProcessId() ? beside || numbered : isRunning(pid))) continue;
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        try { removeTree(it->path().wstring(), false); }  // deletes a link inside, not what it points to. What is in use is tried again by the next one
        catch (const Error&) {}
    }
}

}

WorkFolder::WorkFolder(bool beside) {
    clearOld(beside);
    auto own = joinPath(tempDir(), kName + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    for (int n = 1; n <= 1000; n++) {                     // one that is there: in use, or of a killed program that had our number
        path = beside ? own + L"_" + std::to_wstring(n) : own;
        if (fs::create_directory(longPath(path), ec)) return;
        if (ec || !beside) break;
    }
    throw Error(errorText("Cannot create", path, ec ? ec.value() : ERROR_ALREADY_EXISTS));
}

WorkFolder::~WorkFolder() {
    try { removeTree(path); }
    catch (const std::exception&) {}
}

}
