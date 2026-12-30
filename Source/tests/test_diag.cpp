#include "diag.h"
#include "model.h"
#include "test.h"
#include "version.h"
#include <windows.h>
#include <dbghelp.h>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace forge;

namespace {

struct Settings {                                         // a settings folder for one test
    std::wstring dir; wchar_t old[MAX_PATH]{};
    explicit Settings(const wchar_t* name) : dir(freshDir(name)) {
        GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH);
        SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
    }
    ~Settings() { SetEnvironmentVariableW(L"LOCALAPPDATA", old); }
};
std::string textOf(const std::wstring& file) { auto b = readFile(file); return {b.begin(), b.end()}; }
bool holds(const std::string& text, const char* part) { return text.find(part) != text.npos; }

}

TEST(names_are_taken_out) {
    CHECK(withoutNames(L"Cannot open C:\\Users\\Anna\\x.msu (Windows error 5)") == L"Cannot open C:\\Users\\<user>\\x.msu (Windows error 5)");
    CHECK(withoutNames(L"c:\\users\\Anna") == L"c:\\users\\<user>");
    CHECK(withoutNames(L"Opening \\\\srv01\\it$\\RS\\WinSxS.") == L"Opening \\\\<server>\\<share>\\RS\\WinSxS.");
    CHECK(withoutNames(L"/Source:\"wim:\\\\srv01\\it\\WinSxS.wim:1\"") == L"/Source:\"wim:\\\\<server>\\<share>\\WinSxS.wim:1\"");
    CHECK(withoutNames(L"\\\\?\\UNC\\srv01\\it\\RS") == L"\\\\?\\UNC\\<server>\\<share>\\RS");
    CHECK(withoutNames(L"\\\\srv01") == L"\\\\<server>");
    for (auto same : {L"\\\\?\\D:\\RS\\WinSxS", L"D:\\RS\\amd64_microsoft-windows-users_31bf\\a.dll", L"12:00:01  Start", L"\\\\", L""}) CHECK(withoutNames(same) == same);
}
TEST(names_with_blanks_and_slashes) {
    CHECK(withoutNames(L"\\\\srv\\Users\\Anna Smith\\RS") == L"\\\\<server>\\<share>\\<user>\\RS" && withoutNames(L"\\\\srv\\home$\\Anna") == L"\\\\<server>\\<share>\\<user>");
    CHECK(withoutNames(L"C:\\Users\\Anna Smith\\x.msu") == L"C:\\Users\\<user>\\x.msu" && withoutNames(L"C:\\Users\\O'Brien\\x") == L"C:\\Users\\<user>\\x");
    CHECK(withoutNames(L"\\\\srv\\My Share\\RS") == L"\\\\<server>\\<share>\\RS");
    CHECK(withoutNames(L"//srv01/it/RS and C:/Users/Anna/RS") == L"//<server>/<share>/RS and C:/Users/<user>/RS");
    CHECK(withoutNames(L"https://www.catalog.update.microsoft.com/x") == L"https://www.catalog.update.microsoft.com/x");
    CHECK(withoutNames(L"C:\\Users\\anna.smith", {L"anna"}) == L"C:\\Users\\<user>" && withoutNames(L"\\\\srv\\My Share.", {L"My Share"}) == L"\\\\<server>\\<share>.");
    CHECK(withoutNames(L"Copying \\\\srv\\it to \\\\srv2\\x") == L"Copying \\\\<server>\\<share> to \\\\<server>\\<share>" && withoutNames(L"D:\\\\RS\\x") == L"D:\\\\RS\\x");
    CHECK(withoutNames(L"\\\\srv01 is gone. See D:\\RS") == L"\\\\<server> is gone. See D:\\RS");
}
TEST(names_of_another_user) {
    const std::wstring before = L"D:\\Work belongs to another user of this PC", after = L", who can change what is in it. Choose other folders";
    for (auto who : {L"PC-7\\Anna", L"CONTOSO\\Anna Smith", L"PC\\\u0410\u043d\u043d\u0430"}) CHECK(withoutNames(before + L" (" + who + L")" + after) == before + L" (<user>)" + after);
    CHECK(withoutNames(before + after) == before + after && withoutNames(before + L" (PC\\Anna").find(L"Anna") == std::wstring::npos);
}
TEST(names_with_blanks_at_the_end) {
    CHECK(withoutNames(L"C:\\Users\\John Doe") == L"C:\\Users\\<user>" && withoutNames(L"Cannot open C:\\Users\\Anna Maria Smith (Windows error 5)") == L"Cannot open C:\\Users\\<user> (Windows error 5)" && withoutNames(L"\\\\srv\\home$\\John Doe\nNext") == L"\\\\<server>\\<share>\\<user>\nNext");
    CHECK(withoutNames(L"C:\\Users\\Anna is full") == L"C:\\Users\\<user> is full" && withoutNames(L"C:\\Users\\Anna. The disk is full") == L"C:\\Users\\<user> The disk is full");
}
TEST(names_known_beforehand) {
    CHECK(withoutNames(L"PC-7: job of ANNA, Annapolis stays", {L"anna", L"PC-7", L""}) == L"<name>: job of <name>, Annapolis stays");
    CHECK(withoutNames(L"\\\\srv\\My Share\\RS is gone", {L"My Share"}) == L"\\\\<server>\\<share>\\RS is gone");      // a blank in it
}
TEST(debug_mode_is_remembered) {
    Settings s(L"diag_mode");
    CHECK(setDebug(false) && !debugOn() && loadSetting(L"Debug") == L"0");
    CHECK(setDebug(true) && debugOn() && loadSetting(L"Debug") == L"1");
}
// forge_tests.exe --crash <how>: the program that crashes for the test below
int deeper(int n) { volatile char fill[4096]; fill[0] = (char)n; return n < 0 ? 0 : deeper(n + 1) + fill[0]; }
int crashNow(const char* how) {
    watchForCrashes([] {});
    if (!strcmp(how, "stack")) return deeper(0);
    if (!strcmp(how, "abort")) abort();
    if (!strcmp(how, "both")) { std::thread other([] { abort(); }); abort(); }
    return *(volatile int*)nullptr;
}
TEST(crash_writes_a_dump) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (auto how : {L"access", L"stack", L"abort", L"both", L"off"}) {
        Settings s(L"diag_crash");
        std::filesystem::create_directories(settingsDir());
        bool off = !wcscmp(how, L"off");
        if (off) CHECK(saveSetting(L"Debug", L"0"));      // without a choice, it is on in a test build
        CHECK(_wsystem((L"\"\"" + std::wstring(self) + L"\" --crash " + how + L"\"").c_str()) != 0);
        auto files = dumps();
        CHECK(files.size() == (off || !FORGE_TEST_BUILD ? 0u : 1u));
        if (files.empty()) continue;
        auto bytes = readFile(files[0]);
        MINIDUMP_DIRECTORY* d = nullptr; void* stream = nullptr; ULONG size = 0;
        CHECK(MiniDumpReadDumpStream(bytes.data(), ExceptionStream, &d, &stream, &size) && size);       // says which thread it was
    }
}
TEST(report_holds_no_names) {
    Settings s(L"diag_report \u0410\u043d\u043d\u0430 \u0141");
    auto home = settingsDir(), plain = freshDir(L"diag_unpacked");              // tar cannot unpack where the names are not plain
    putFile(home + L"\\log.txt", "Looking at \\\\srv01\\it\\RS\r\nC:\\Users\\Anna\\a.msu\r\nD:\\Work belongs to another user of this PC (PC-7\\Anna), who can change what is in it.\r\n");
    putFile(home + L"\\crash-1.dmp", "MDMPx");
    CHECK(saveSetting(L"CopyShare", L"\\\\srv01\\it\\RS") && saveSetting(L"Proxy", L"proxy01:8080") && dumps().size() == 1);
    CHECK(saveSetting(L"CopyShare26100", L"\\\\srv02\\my it\\Wims") && saveSetting(L"CopyFolder22621", L"C:\\Users\\Anna\\Wims") && saveSetting(L"CopyUsb26100", L"Repair\\Wims") && saveSetting(L"CopyUsb26100Drive", L"0000BEEF Annas stick"));
    putFile(home + L"\\crash-1 - \u041a\u043e\u043f.dmp", "MDMPy");
    std::vector<Row> rows{{L"26200.3000", L"Professional", L"2026-12-23", 7, 0, 0, L"0.1", L"C:\\Users\\Anna\\b.wim", L"id1"}};
    for (bool with : {false, true}) {
        auto out = plain + (with ? L"\\with" : L"\\without");
        makeReport(out + L".zip", L"", rows, with);
        auto zip = readFile(out + L".zip");
        CHECK(firstBytes(out + L".zip").substr(0, 2) == "PK" && std::string(zip.begin(), zip.end()).find("./") == std::string::npos);       // Explorer shows no names that begin so
        std::filesystem::create_directories(out);
        CHECK(_wsystem((L"%SystemRoot%\\System32\\tar.exe -xf \"" + out + L".zip\" -C \"" + out + L"\"").c_str()) == 0);
        std::string all;
        for (auto name : {L"report.txt", L"log.txt"}) all += textOf(out + L"\\" + name);
        CHECK(holds(all, "WinSxSForge " ) && holds(all, "26200.3000") && holds(all, "Looking at \\\\<server>\\<share>\\RS") && holds(all, "CopyShare="));
        CHECK(holds(all, "CopyShare26100=\\\\<server>\\<share>\\Wims") && holds(all, "CopyFolder22621=") && holds(all, "CopyUsb26100=Repair\\Wims") && holds(all, "CopyUsb26100Drive=<drive>") && !holds(all, "CopyUsb28000"));
        CHECK(!holds(all, "srv02") && !holds(all, "my it") && !holds(all, "BEEF") && !holds(all, "stick"));
        CHECK(!holds(all, "srv01") && !holds(all, "proxy01") && !holds(all, "Anna") && !holds(all, "PC-7") && holds(all, "another user of this PC (<user>), who can change what is in "));     // "it" is a share here
        CHECK(present(out + L"\\crash-1.dmp") == with);
    }
    CHECK_THROWS(makeReport(s.dir + L"\\none\\a.zip", L"", rows, false));
    CHECK_NOTHROW((makeReport(s.dir + L"\\\u043e\u0442\u0447 \u0141.zip", L"", rows, false), 0));
    CHECK(!present(home + L"\\report") && !present(home + L"\\report.zip"));                  // nothing is left of making it
}
