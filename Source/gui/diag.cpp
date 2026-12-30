#include "diag.h"
#include "flow.h"
#include "model.h"
#include "util.h"
#include "version.h"
#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <regex>

namespace fs = std::filesystem;

namespace forge {

namespace {

std::atomic<int> debug{-1};                               // -1: not read yet

std::wstring environment(const wchar_t* name) {
    wchar_t text[1024];
    DWORD n = GetEnvironmentVariableW(name, text, (DWORD)std::size(text));
    return n < std::size(text) ? std::wstring(text, n) : L"";
}

std::wstring fromRegistry(const wchar_t* name) {
    wchar_t text[128] = L"";
    DWORD bytes = sizeof text, number = 0, size = sizeof number;
    const auto key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, text, &bytes)) return text;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &number, &size) ? L"?" : std::to_wstring(number);
}

bool sameAt(const std::wstring& text, size_t at, const std::wstring& part) {
    return at + part.size() <= text.size() && CompareStringOrdinal(text.data() + at, (int)part.size(), part.data(), (int)part.size(), TRUE) == CSTR_EQUAL;
}
bool slash(wchar_t c) { return c == L'\\' || c == L'/'; }

// The dump is written by a thread of its own: the one that crashed may have no stack left, and must not go on working behind the message
struct Crash { HANDLE happened = nullptr, written = nullptr, told = nullptr; EXCEPTION_POINTERS* exception = nullptr; DWORD thread = 0, writer = 0; void (*tell)() = nullptr; wchar_t file[MAX_PATH] = L""; } crash;

bool writeDump(const wchar_t* file) {                      // allocates nothing: the heap may be what is broken
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    MINIDUMP_EXCEPTION_INFORMATION info{crash.thread, crash.exception, FALSE};
    auto what = MINIDUMP_TYPE(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
    bool ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, what, &info, nullptr, nullptr);
    CloseHandle(h);
    if (!ok) DeleteFileW(file);
    return ok;
}

DWORD WINAPI waitForCrash(void*) {
    WaitForSingleObject(crash.happened, INFINITE);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t file[MAX_PATH + 32];
    swprintf(file, std::size(file), L"%s\\crash-%04d%02d%02d-%02d%02d%02d.dmp", crash.file, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const bool ok = writeDump(file);
    SetEvent(crash.written);
    if (ok) crash.tell();
    SetEvent(crash.told);
    return 0;
}

long crashed(EXCEPTION_POINTERS* e) {
    static std::atomic<bool> once{false};
    if (debug != 1 || GetCurrentThreadId() == crash.writer) return EXCEPTION_CONTINUE_SEARCH;
    if (once.exchange(true)) Sleep(INFINITE);             // another thread was first, and ends the program
    crash.exception = e;
    crash.thread = GetCurrentThreadId();
    SetEvent(crash.happened);
    // A dump that is stuck must not keep the program, and the lock on the source, for ever; the user may take any time to read
    if (WaitForSingleObject(crash.written, 60'000) == WAIT_OBJECT_0) WaitForSingleObject(crash.told, INFINITE);
    return EXCEPTION_EXECUTE_HANDLER;
}

std::vector<uint8_t> bytesOf(const std::wstring& text) { auto s = utf8(text); return {s.begin(), s.end()}; }

}

bool debugOn() {
    if (debug < 0) {
        auto set = loadSetting(L"Debug");
        debug = set.empty() ? FORGE_TEST_BUILD : set == L"1";
    }
    return debug == 1;
}

bool setDebug(bool on) {
    debug = on;
    return saveSetting(L"Debug", on ? L"1" : L"0");
}

std::wstring systemText() {
    MEMORYSTATUSEX memory{sizeof memory};
    GlobalMemoryStatusEx(&memory);
    return L"WinSxSForge " + wide(FORGE_VERSION_TEXT) + (FORGE_TEST_BUILD ? L" (test build)" : L"") + L", Windows " + fromRegistry(L"DisplayVersion") + L" build " + fromRegistry(L"CurrentBuildNumber") + L"." + fromRegistry(L"UBR")
        + L" " + fromRegistry(L"EditionID") + L", memory " + sizeText(memory.ullTotalPhys) + L", " + sizeText(memory.ullAvailPhys) + L" free, " + std::to_wstring(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) + L" processors";
}

std::wstring folderText(const std::wstring& folder) {
    if (folder.empty()) return L"no folder";
    if (folder.starts_with(L"\\\\") || GetDriveTypeW(folder.substr(0, 3).c_str()) == DRIVE_REMOTE) return L"network";              // asking a server that is gone takes a minute
    auto volume = joinPath(volumeOf(folder), L"");
    wchar_t system[64] = L"?";
    GetVolumeInformationW(volume.c_str(), nullptr, 0, nullptr, nullptr, nullptr, system, (DWORD)std::size(system));
    ULARGE_INTEGER free{}, total{};
    GetDiskFreeSpaceExW(volume.c_str(), &free, &total, nullptr);
    auto type = GetDriveTypeW(volume.c_str());
    return std::wstring(type == DRIVE_REMOVABLE ? L"removable" : type == DRIVE_FIXED ? L"fixed disk" : L"other drive")
        + L", " + system + L", " + sizeText(free.QuadPart) + L" free of " + sizeText(total.QuadPart);
}

void keepStackForCrash() {
    ULONG bytes = 32 << 10;
    SetThreadStackGuarantee(&bytes);
}

void watchForCrashes(void (*tell)()) {
    debugOn();                                            // read now: a program that has crashed should do as little as possible
    auto dir = settingsDir();
    if (dir.empty() || dir.size() >= std::size(crash.file)) return;
    dir.copy(crash.file, dir.size());
    crash.tell = tell;
    crash.written = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    crash.happened = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    crash.told = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE thread = crash.happened && crash.written && crash.told ? CreateThread(nullptr, 0, waitForCrash, nullptr, 0, &crash.writer) : nullptr;
    if (!thread) return;
    CloseHandle(thread);
    keepStackForCrash();
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG { return crashed(e); });
    // What the C++ library ends the program for does not come there. All of it ends in abort()
    static void (*const aborted)(int) = [](int) {
        signal(SIGABRT, aborted);                         // it is reset at each call, and a second thread may abort too
        CONTEXT here;
        RtlCaptureContext(&here);
        EXCEPTION_RECORD record{(DWORD)STATUS_FATAL_APP_EXIT, EXCEPTION_NONCONTINUABLE};
        EXCEPTION_POINTERS both{&record, &here};
        crashed(&both);
    };
    signal(SIGABRT, aborted);
    _set_abort_behavior(0, _WRITE_ABORT_MSG);
    _set_purecall_handler([] { abort(); });
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { abort(); });
}

std::vector<std::wstring> dumps() {
    std::vector<std::wstring> files;
    std::error_code none;
    for (auto& f : fs::directory_iterator(settingsDir(), none)) if (f.path().extension() == L".dmp") files.push_back(f.path().wstring());
    std::ranges::sort(files);
    return files;
}

std::wstring withoutNames(const std::wstring& text, std::vector<std::wstring> words) {
    auto wordEnds = [&](size_t i) { return i >= text.size() || !(iswalnum(text[i]) || text[i] == L'-' || text[i] == L'_'); };
    std::wstring out;
    size_t at = 0;
    // One part of a path. If a slash ends it, all before that is the name, also blanks; else it goes to the first blank, or as far as a name that is known
    auto part = [&](const wchar_t* instead, bool person = false) {
        size_t end = at;
        while (end < text.size() && !slash(text[end]) && !wcschr(L"\"<>|:\r\n", text[end]) && !(iswspace(text[end]) && end + 2 < text.size() && slash(text[end + 1]) && slash(text[end + 2]))) end++;
        if (end == text.size() || !slash(text[end])) {
            for (end = at; end < text.size() && !iswspace(text[end]) && !wcschr(L"\"<>|,;:", text[end]);) end++;
            for (auto& w : words) if (sameAt(text, at, w) && wordEnds(at + w.size())) end = std::max(end, at + w.size());
            // "John Doe" at the end of a path. shortcut: told from the rest of a sentence by the capital letter, "John doe" keeps its "doe"; ask Windows for the names of the profiles if that is not enough
            while (person && end > at && end + 1 < text.size() && text[end] == L' ' && iswupper(text[end + 1]) && text[end + 2] != L':' && text[end - 1] != L'.') for (end++; end < text.size() && !iswspace(text[end]) && !wcschr(L"\"<>|,;:", text[end]);) end++;
        }
        auto was = text.substr(at, end - at);
        if (end > at) out += instead;
        at = end;
        return was;
    };
    auto more = [&] {                                     // over the slash, if a name follows
        if (at + 1 >= text.size() || !slash(text[at]) || slash(text[at + 1]) || iswspace(text[at + 1])) return false;
        out += text[at++];
        return true;
    };
    auto server = [&] {
        part(L"<server>");
        if (!more()) return;
        auto share = part(L"<share>");
        for (auto homes : {L"Users", L"Users$", L"Home", L"Home$", L"Homes", L"Profiles", L"Profiles$"}) if (NoCaseEqual()(share, homes)) { if (more()) part(L"<user>", true); return; }
    };
    while (at < text.size()) {
        const wchar_t before = at ? text[at - 1] : L' ', next = at + 2 < text.size() ? text[at + 2] : L' ';
        if (sameAt(text, at, L"\\\\?\\UNC\\")) { out += text.substr(at, 8); at += 8; server(); continue; }
        // Not https:// or D:\\, and not the \\?\ and \\.\ of Windows
        if (slash(text[at]) && next != L' ' && text[at + 1] == text[at] && !slash(before) && !slash(next) && !iswspace(next) && next != L'?' && next != L'.' && (before != L':' || (text[at] == L'\\' && at >= 4 && sameAt(text, at - 4, L"wim:")))) { out += text.substr(at, 2); at += 2; server(); continue; }
        if (slash(text[at]) && sameAt(text, at + 1, L"Users") && at + 6 < text.size() && slash(text[at + 6])) { out += text.substr(at, 7); at += 7; part(L"<user>", true); continue; }
        // What guardFolder in folder.cpp says
        if (constexpr std::wstring_view other = L" belongs to another user of this PC ("; sameAt(text, at, std::wstring(other))) {
            out += other, out += L"<user>", at += other.size();
            at = std::min({text.find(L"), who", at), text.find_first_of(L"\r\n", at), text.size()});              // a name can have a bracket
            continue;
        }
        size_t known = 0;
        if (!iswalnum(before)) for (auto& w : words) if (sameAt(text, at, w) && (at + w.size() == text.size() || !iswalnum(text[at + w.size()]))) known = std::max(known, w.size());
        if (known) out += L"<name>", at += known;
        else out += text[at++];
    }
    return out;
}

namespace {

// The settings that say something about an error, with their values
std::vector<std::pair<std::wstring, std::wstring>> settingsToTell() {
    std::vector<std::pair<std::wstring, std::wstring>> all;
    for (auto name : {L"Folder", L"WorkFolder", L"DownloadsFolder", L"SaveIn", L"CopyTo", L"CopyShare", L"CopyFolder", L"NameParts", L"KeepDays", L"DownloadDays", L"DownloadMonths", L"Debug", L"Proxy"}) all.push_back({name, loadSetting(name)});
    // The places that are saved for a Windows, if there are any
    for (auto kind : {Target::Share, Target::Folder, Target::Usb}) for (auto family : kFamilies) for (auto more : {L"", L"List", L"Drive"})
        if (auto name = placeKey(kind, family) + more, value = loadSetting(name.c_str()); !value.empty()) all.push_back({name, value});
    return all;
}

}

std::vector<std::wstring> namesToHide() {
    std::vector<std::wstring> words{environment(L"USERNAME"), environment(L"COMPUTERNAME"), environment(L"USERDOMAIN"), fs::path(environment(L"USERPROFILE")).filename().wstring()};
    for (auto& [name, value] : settingsToTell()) {
        if (name == L"Proxy") {                           // "server:80", or "http=server:80;https=other:80"
            static const std::wregex one(L"([^;=:/\\s]+)(:\\d+)?/?(?=[;\\s]|$)");
            for (std::wsregex_iterator i(value.begin(), value.end(), one), end; i != end; ++i) words.push_back((*i)[1]);
        }
        if (!value.starts_with(L"\\\\")) continue;
        auto server = value.substr(2, value.find(L'\\', 2) - 2);                  // the names of a share can have blanks
        words.push_back(server);
        auto rest = value.substr(std::min(value.size(), server.size() + 3));
        words.push_back(rest.substr(0, rest.find(L'\\')));
    }
    return words;
}

std::wstring reportText(const std::wstring& folder, const std::vector<Row>& rows, bool forAi) {
    std::wstring settings;
    for (auto& [name, value] : settingsToTell()) settings += name + L"=" + (value.empty() ? value : name == L"Proxy" ? L"<server>" : name.ends_with(L"Drive") ? L"<drive>" : forAi && name.starts_with(L"CopyUsb") ? value.substr(value.rfind(L'\\') + 1) : value) + L"\n";          // the name of a drive can be that of a person
    auto text = systemText() + L"\nThe folder is on: " + folderText(folder) + L"\n\nSettings\n" + settings + L"\nLoaded\n";
    for (auto& r : rows) text += r.build + L"  " + r.edition + L"  loaded " + r.loaded + L", added " + std::to_wstring(r.added) + L", replaced " + std::to_wstring(r.replaced) + L", left out " + std::to_wstring(r.skipped) + L", " + r.source + L"\n";
    return text;
}

void makeReport(const std::wstring& zip, const std::wstring& folder, const std::vector<Row>& rows, bool withDumps) {
    auto home = settingsDir(), dir = joinPath(home, L"report");
    std::error_code none;
    fs::remove_all(dir, none);
    if (home.empty() || (!fs::create_directories(dir, none) && none)) throw Error("Cannot create " + utf8(dir) + ".");
    const auto made = joinPath(home, L"report.zip");
    struct End { std::wstring dir, made; ~End() { std::error_code e; fs::remove_all(dir, e); fs::remove(made, e); } } end{dir, made};

    const auto words = namesToHide();
    writeFile(joinPath(dir, L"report.txt"), bytesOf(withoutNames(reportText(folder, rows), words)));
    for (auto name : {L"log.txt", L"log_old.txt"}) {
        auto file = joinPath(home, name);
        if (!fs::exists(file, none)) continue;
        // Shared for writing, unlike readFile: the worker has it open
        HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot open", file, GetLastError()));
        std::string bytes((size_t)fs::file_size(file, none), '\0');
        DWORD n = 0;
        ReadFile(h, bytes.data(), (DWORD)bytes.size(), &n, nullptr);
        CloseHandle(h);
        bytes.resize(n);
        writeFile(joinPath(dir, name), bytesOf(withoutNames(wide(bytes), words)));
    }
    int number = 0;                                       // instead of the names, which can be anything if the user has copied one
    if (withDumps) for (auto& d : dumps()) if (!CopyFileW(d.c_str(), joinPath(dir, L"crash-" + std::to_wstring(++number) + L".dmp").c_str(), FALSE)) throw Error(errorText("Cannot copy", d, GetLastError()));

    // tar.exe is a part of Windows and makes zip files. It gets only plain names, here and beside here: in others, not every character reaches it
    wchar_t system[MAX_PATH] = L"";
    GetSystemDirectoryW(system, MAX_PATH);
    auto tar = joinPath(system, L"tar.exe"), line = std::wstring(L"tar.exe -a -c -f ..\\report.zip");
    for (auto& f : fs::directory_iterator(dir)) line += L" " + f.path().filename().wstring();
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(tar.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &start, &process)) throw Error(errorText("Cannot start", tar, GetLastError()));
    DWORD code = 1;
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (code) throw Error("Cannot make the zip file " + utf8(made) + ".");
    if (!CopyFileW(made.c_str(), zip.c_str(), FALSE)) throw Error(errorText("Cannot write", zip, GetLastError()));
}

}
