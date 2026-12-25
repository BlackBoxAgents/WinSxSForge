#include "cab.h"
#include <windows.h>
#include <fdi.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>

namespace forge {

namespace {

// FDI is C code: an exception must not pass through it, so a callback keeps it here and returns -1
struct Context {
    const std::wstring& cab;
    const std::wstring& dir;
    const std::function<bool(const std::wstring&)>& wanted;
    std::vector<std::wstring> names;
    std::exception_ptr thrown;
    HANDLE file = INVALID_HANDLE_VALUE;                   // the file being written
    std::wstring name, path;                              // its name in the CAB and on disk
};
thread_local Context* context;                           // FDI's file callbacks get no user pointer
const char* const kCabName = "cab";                       // what FDI asks to open; the real path is in the context

std::wstring ansi(const char* s) {
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n);
    return w;
}

FNALLOC(onAlloc) { return malloc(cb); }
FNFREE(onFree) { free(pv); }
FNOPEN(onOpen) {
    (void)oflag; (void)pmode;
    if (strcmp(pszFile, kCabName)) return -1;
    HANDLE h = CreateFileW(longPath(context->cab).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    return h == INVALID_HANDLE_VALUE ? -1 : (INT_PTR)h;
}
FNREAD(onRead) {
    DWORD n = 0;
    return ReadFile((HANDLE)hf, pv, cb, &n, nullptr) ? n : (UINT)-1;
}
FNWRITE(onWrite) {
    DWORD n = 0;
    if (WriteFile((HANDLE)hf, pv, cb, &n, nullptr) && n == cb) return n;
    DWORD error = GetLastError();
    auto full = diskFullText(context->dir, error);
    context->thrown = std::make_exception_ptr(Error(full.empty() ? errorText("Cannot write", context->path, error) : full));
    return (UINT)-1;
}
FNCLOSE(onClose) {
    if ((HANDLE)hf == context->file) context->file = INVALID_HANDLE_VALUE;
    return CloseHandle((HANDLE)hf) ? 0 : -1;
}
FNSEEK(onSeek) {
    DWORD at = SetFilePointer((HANDLE)hf, dist, nullptr, seektype);       // SEEK_SET, _CUR and _END have the values of FILE_BEGIN, ...
    return at == INVALID_SET_FILE_POINTER ? -1 : (long)at;
}

INT_PTR copyFile(Context& c, PFDINOTIFICATION n) {
    std::wstring name = (n->attribs & _A_NAME_IS_UTF) ? wide(n->psz1) : ansi(n->psz1);
    // The names are not ours: one that leaves dir is an attack, not a damaged file
    if (!isSafeRelative(name)) throw Error(utf8(c.cab) + " has a file with a path that points outside the target folder: " + utf8(name));
    std::replace(name.begin(), name.end(), L'/', L'\\');  // under \\?\ a / is just a character
    if (c.wanted && !c.wanted(name)) return 0;
    std::filesystem::path full = longPath(joinPath(c.dir, name));
    std::error_code ec;
    std::filesystem::create_directories(full.parent_path(), ec);
    if (ec) throw Error(errorText("Cannot create", full.parent_path().wstring(), ec.value()));
    c.file = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (c.file == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot create", full.wstring(), GetLastError()));
    c.name = std::move(name);
    c.path = full.wstring();
    return (INT_PTR)c.file;
}

FNFDINOTIFY(onNotify) {
    Context& c = *context;
    try {
        switch (fdint) {
        case fdintCOPY_FILE: return copyFile(c, pfdin);
        case fdintCLOSE_FILE_INFO:
            c.file = INVALID_HANDLE_VALUE;
            if (!CloseHandle((HANDLE)pfdin->hf)) throw Error(errorText("Cannot write", c.path, GetLastError()));
            c.names.push_back(c.name);
            return TRUE;
        case fdintPARTIAL_FILE:                                 // the last part of a split CAB starts with the end of a file
        case fdintNEXT_CABINET: throw Error(utf8(c.cab) + " is split over several files, which is not supported");
        default: return 0;
        }
    }
    catch (...) { c.thrown = std::current_exception(); return -1; }
}

}

std::vector<std::wstring> extractCab(const std::wstring& cab, const std::wstring& dir, const std::function<bool(const std::wstring&)>& wanted) {
    Context c{cab, dir, wanted};
    ERF erf{};
    HFDI fdi = FDICreate(onAlloc, onFree, onOpen, onRead, onWrite, onClose, onSeek, cpuUNKNOWN, &erf);
    if (!fdi) throw Error("Cannot read " + utf8(cab) + ": the cabinet library failed to start");
    context = &c;
    BOOL ok = FDICopy(fdi, const_cast<char*>(kCabName), const_cast<char*>(""), 0, onNotify, nullptr, nullptr);
    FDIDestroy(fdi);
    context = nullptr;
    if (c.file != INVALID_HANDLE_VALUE) CloseHandle(c.file);          // a file that was cut off is left closed
    if (c.thrown) std::rethrow_exception(c.thrown);
    if (!ok) throw Error(utf8(cab) + " is damaged or is not a CAB file (cabinet error " + std::to_string(erf.erfOper) + ")");
    return std::move(c.names);
}

}
