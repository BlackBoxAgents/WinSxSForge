#include "test.h"
#include "source.h"
#include <windows.h>
#include <chrono>
#include <thread>
using namespace forge;
using namespace std::chrono_literals;
namespace fs = std::filesystem;


TEST(root_choice) {                                      // Review Focus 1
    CHECK(rootFromChoice(L"D:\\My Repair\\26200\\") == L"D:\\My Repair\\26200");
    CHECK(rootFromChoice(L"  D:/My Repair//26200/ ") == L"D:\\My Repair\\26200");
    CHECK(rootFromChoice(L"D:\\RS\\WinSxS") == L"D:\\RS"); CHECK(rootFromChoice(L"D:\\RS\\winsxs\\") == L"D:\\RS");
    CHECK(rootFromChoice(L"\\\\srv\\share\\RS") == L"\\\\srv\\share\\RS"); CHECK(rootFromChoice(L"D:\\") == L"D:\\");
    CHECK(rootFromChoice(L"\\\\srv\\share\\RS\\WinSxS\\") == L"\\\\srv\\share\\RS");
    CHECK(rootFromChoice(L"D:\\WinSxS") == L"D:\\");
    CHECK(rootFromChoice(L"D:\\RS\\x\\..\\26200") == L"D:\\RS\\26200");
    CHECK_THROWS(rootFromChoice(L"C:\\Windows\\WinSxS")); CHECK_THROWS(rootFromChoice(L"c:\\windows\\x\\y"));
    CHECK_NOTHROW(rootFromChoice(L"C:\\Windowsx"));
    CHECK_THROWS(rootFromChoice(L"\\\\?\\C:\\Windows\\WinSxS")); CHECK_THROWS(rootFromChoice(L"\\\\?\\D:\\RS")); CHECK_THROWS(rootFromChoice(L"\\\\.\\C:\\x")); CHECK_THROWS(rootFromChoice(L"//?/C:/Windows"));
    CHECK_THROWS(rootFromChoice(L"relative\\path")); CHECK_THROWS(rootFromChoice(L"\\rooted")); CHECK_THROWS(rootFromChoice(L"D:rel")); CHECK_THROWS(rootFromChoice(L""));
}

TEST(no_case_names) {
    NoCaseHash h; NoCaseEqual eq;
    CHECK(eq(L"Ab\\C", L"aB\\c") && h(L"Ab\\C") == h(L"aB\\c"));
    CHECK(eq(L"\u00e9\u03c3", L"\u00c9\u03a3") && h(L"\u00e9\u03c3") == h(L"\u00c9\u03a3"));   // e acute, sigma
    CHECK(!eq(L"ab", L"abc") && !eq(L"ab", L"ac"));
    FileMap m; m[L"A\\b"] = 1;
    CHECK(m.contains(L"a\\B"));
}

static void component(const std::wstring& root, const wchar_t* name) { fs::create_directories(root + L"\\WinSxS\\" + name); }

TEST(family_detection) {
    auto root = freshDir(L"family");
    Progress p;
    RepairSource s(root, p);
    CHECK(s.family() == 0);                                              // empty
    fs::create_directories(root + L"\\WinSxS\\Manifests");               // not a component
    CHECK(s.family() == 0);
    component(root, L"amd64_microsoft.net_31bf3856ad364e35_10.0.15920.0_none_0123456789abcdef");   // listed before ntdll or not, no help
    component(root, L"amd64_other_31bf3856ad364e35_10.0.27000.1_none_0123456789abcdef");
    try { s.family(); CHECK(!"threw"); }                                 // components but no ntdll
    catch (const Error& e) { CHECK(std::string(e.what()).find("If a first load was interrupted, move the WinSxS folder somewhere else and start again.") != std::string::npos); }
    component(root, L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef");
    CHECK(s.family() == 26100);
    component(root, L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.26100.9999_none_fedcba9876543210");
    CHECK(s.family() == 26100);
    component(root, L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.28000.500_none_0123456789abcdef");
    try { s.family(); CHECK(!"threw"); }
    catch (const Error& e) { std::string m = e.what(); CHECK(m.find("26100") != m.npos && m.find("28000") != m.npos); }
    auto r2 = freshDir(L"family2"); RepairSource s2(r2, p);
    component(r2, L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.28000.500_none_0123456789abcdef");
    CHECK(s2.family() == 28000);
    auto r3 = freshDir(L"family3"); RepairSource s3(r3, p);
    component(r3, L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.29500.1_none_0123456789abcdef");    // not in the table
    CHECK(s3.family() == 29500);
}

TEST(inventory) {
    auto root = freshDir(L"inventory");
    Progress p;
    RepairSource s(root, p);
    CHECK(s.inventory().empty());
    putFile(root + L"\\WinSxS\\A\\x.dll", "12345");
    putFile(root + L"\\WinSxS\\A\\sub\\y.dll", "1");
    putFile(root + L"\\WinSxS\\Manifests\\m.manifest", "");
    auto inv = s.inventory();
    CHECK(inv.size() == 3 && inv.at(L"a\\X.DLL") == 5 && inv.at(L"A\\sub\\y.dll") == 1 && inv.at(L"Manifests\\m.manifest") == 0);
}

TEST(move_rules) {
    auto root = freshDir(L"move");
    Progress p;
    RepairSource s(root, p);
    const std::string dcn("DCN\x01zzzz", 8);
    putFile(root + L"\\WinSxS\\Old\\compressed.dll", dcn);
    putFile(root + L"\\WinSxS\\Old\\whole.dll", "whole-old");
    putFile(root + L"\\WinSxS\\Old\\other.dll", "other");
    putFile(root + L"\\WinSxS\\Old\\present.dll", "present");
    auto have = s.inventory();
    s.newStaging();
    CHECK(fs::is_directory(s.staged()));
    auto st = [&](const wchar_t* rel, std::string_view c) { putFile(s.staged() + L"\\" + rel, c); };
    st(L"Old\\compressed.dll", "WHOLE-NEW!!");                      // compressed replaced by whole
    st(L"Old\\whole.dll", dcn);                                      // whole not replaced by compressed
    st(L"Old\\added.dll", "added");                                  // missing file added to existing folder
    st(L"New\\a.dll", "aaa"); st(L"New\\sub\\b.dll", "bb");          // new component arrives
    FileMap files{{L"Old\\compressed.dll", 11}, {L"Old\\whole.dll", 8}, {L"Old\\added.dll", 5}, {L"New\\a.dll", 3}, {L"New\\sub\\b.dll", 2}};
    auto r = s.moveStaged(files, have);
    CHECK(r.added == 3 && r.replaced == 1 && r.bytes == 11 + 5 + 3 + 2);
    auto inv = s.inventory();
    CHECK(inv.size() == 7);
    CHECK(inv.at(L"Old\\compressed.dll") == 11 && inv.at(L"Old\\whole.dll") == 9 && inv.at(L"Old\\other.dll") == 5);
    CHECK(inv.at(L"Old\\added.dll") == 5 && inv.at(L"New\\sub\\b.dll") == 2);
    CHECK(!fs::exists(root + L"\\_staging"));
}

TEST(move_interrupted) {                                 // what can really happen: part of it arrived, a new run fills staging with the rest
    auto root = freshDir(L"move_interrupted");
    Progress p;
    RepairSource s(root, p);
    putFile(root + L"\\WinSxS\\Old\\one.dll", "first-run");
    putFile(root + L"\\WinSxS\\Done\\d.dll", "d");
    s.newStaging();
    putFile(s.staged() + L"\\Old\\two.dll", "two");
    putFile(s.staged() + L"\\New\\a.dll", "a");
    auto r = s.moveStaged({{L"Old\\two.dll", 3}, {L"New\\a.dll", 1}}, s.inventory());
    CHECK(r.added == 2 && r.bytes == 4);
    auto inv = s.inventory();
    CHECK(inv.size() == 4 && inv.at(L"Old\\one.dll") == 9 && inv.at(L"Old\\two.dll") == 3 && inv.at(L"New\\a.dll") == 1);
    CHECK(!fs::exists(root + L"\\_staging"));
}

TEST(move_while_scanned) {                               // a virus scanner has a file of the new component open: Windows then refuses to move its folder (error 5)
    auto root = freshDir(L"move_scanned");
    Progress p;
    RepairSource s(root, p);
    s.newStaging();
    putFile(s.staged() + L"\\New\\a.exe", "1");
    HANDLE h = CreateFileW((s.staged() + L"\\New\\a.exe").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    std::thread scanner([&] { std::this_thread::sleep_for(3s); CloseHandle(h); });        // longer than moveFile() waits for a single file
    CHECK_NOTHROW(s.moveStaged({{L"New\\a.exe", 1}}, s.inventory()));
    scanner.join();
    CHECK(fs::exists(s.winsxs() + L"\\New\\a.exe"));
}

TEST(move_vanished_file) {                               // antivirus took a staged file: never a silent skip
    auto root = freshDir(L"move_vanished");
    Progress p;
    RepairSource s(root, p);
    putFile(root + L"\\WinSxS\\Old\\compressed.dll", std::string("DCN\x01zzzz", 8));
    s.newStaging();
    CHECK_THROWS(s.moveStaged({{L"Old\\compressed.dll", 11}}, s.inventory()));       // meant to replace the compressed one
    CHECK(s.inventory().at(L"Old\\compressed.dll") == 8);
    CHECK_THROWS(s.moveStaged({{L"Old\\added.dll", 1}}, s.inventory()));
    CHECK(fs::exists(root + L"\\_staging"));                // kept, as in the script
}

// The lock is held by a handle the test opens. The wait is shortened so the tests do not sit for 5 s.
struct LockHolder {
    HANDLE h;
    explicit LockHolder(const std::wstring& root) : h(CreateFileW((root + L"\\_running.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, 0, nullptr)) {}
    void release() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    ~LockHolder() { release(); }
};

TEST(lock_waits_and_continues) {
    auto root = freshDir(L"lock_wait");
    RepairSource::lockPoll = 20ms;
    LockHolder other(root);
    CHECK(other.h != INVALID_HANDLE_VALUE);
    Progress p; std::wstring log; bool ok = false;
    p.log = [&](const std::wstring& m) { log += m + L"\n"; };
    std::thread t([&] { RepairSource s(root, p); ok = true; });
    std::this_thread::sleep_for(150ms);
    CHECK(!ok && log.find(L"Another run is updating " + root + L".") != log.npos);
    other.release();
    t.join();
    CHECK(ok && log.find(L"The other run finished. Starting.") != log.npos);
    RepairSource again(root, p);                         // the first one let go of the lock when it ended
}

// Between "delete this file" and the close of the last handle, Windows answers "access denied" instead of "in use"
TEST(lock_being_deleted) {
    auto root = freshDir(L"lock_deleted");
    HANDLE h = CreateFileW((root + L"\\_running.lock").c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, 0, nullptr);
    FILE_DISPOSITION_INFO gone{TRUE};
    CHECK(SetFileInformationByHandle(h, FileDispositionInfo, &gone, sizeof gone));
    CHECK(CreateFileW((root + L"\\_running.lock").c_str(), GENERIC_READ, 0, nullptr, OPEN_ALWAYS, 0, nullptr) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
    std::thread t([&] { std::this_thread::sleep_for(300ms); CloseHandle(h); });
    Progress p;
    std::string what;
    try { RepairSource s(root, p); } catch (const Error& e) { what = e.what(); }
    t.join();
    CHECK(what == "");
    if (!what.empty()) printf("  got: %s\n", what.c_str());
}

TEST(lock_no_permission) {
    auto root = freshDir(L"lock_permission");
    fs::create_directories(root + L"\\WinSxS");
    auto icacls = [&](const std::wstring& args) { return _wsystem((L"icacls.exe \"" + root + L"\" " + args + L" >nul").c_str()) == 0; };
    CHECK(icacls(L"/deny *S-1-1-0:(WD)"));                // nobody may create files here
    Progress p;
    std::string what;
    auto start = std::chrono::steady_clock::now();
    try { RepairSource s(root, p); } catch (const Error& e) { what = e.what(); }
    auto took = std::chrono::steady_clock::now() - start;
    CHECK(icacls(L"/remove:d *S-1-1-0"));
    CHECK(what.find("_running.lock (Windows error 5)") != what.npos && took < 5s);
}

TEST(lock_cancel) {
    auto root = freshDir(L"lock_cancel");
    RepairSource::lockPoll = 20ms;
    LockHolder other(root);
    Progress p; bool cancelled = false;
    std::thread t([&] { try { RepairSource s(root, p); } catch (const Cancelled&) { cancelled = true; } });
    std::this_thread::sleep_for(100ms);
    p.cancel = true;
    t.join();
    CHECK(cancelled);
    other.release();
    Progress q;
    CHECK_NOTHROW(RepairSource(root, q));
}
