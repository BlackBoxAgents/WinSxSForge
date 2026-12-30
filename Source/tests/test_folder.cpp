// Deleting while another user puts links in the way, and who may change the folders of the program
#include "fakes.h"
#include "folder.h"
#include "source.h"
#include "tempstore.h"
#include <windows.h>
#include <aclapi.h>
#include <winioctl.h>
#include <sddl.h>
#include <chrono>
#include <set>
#include <thread>
using namespace forge;
namespace fs = std::filesystem;

namespace {

constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

void link(const std::wstring& at, const std::wstring& to) { CHECK(_wsystem((L"mklink /J \"" + at + L"\" \"" + to + L"\" >nul").c_str()) == 0); }

// What another user could do between two entries. If Windows refuses it, all is well too
void swapFor(const std::wstring& dir, const std::wstring& outside) {
    std::error_code ec;
    fs::rename(dir, dir + L"_away", ec);
    if (!ec) link(dir, outside);
}

// Makes a link of the folder itself, which works when it is empty
bool turnIntoLink(const std::wstring& dir, const std::wstring& to) {
    for (auto& e : fs::directory_iterator(dir)) fs::remove_all(e.path());
    const std::wstring name = L"\\??\\" + to;
    std::vector<uint8_t> data(8 + 8 + (name.size() + 2) * 2);
    auto word = [&](size_t at, size_t value) { data[at] = (uint8_t)value, data[at + 1] = (uint8_t)(value >> 8); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    memcpy(data.data(), &tag, 4);
    word(4, data.size() - 8), word(10, name.size() * 2), word(12, name.size() * 2 + 2);
    memcpy(data.data() + 16, name.data(), name.size() * 2);
    HANDLE h = CreateFileW(dir.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    DWORD n = 0;
    const bool done = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, data.data(), (DWORD)data.size(), nullptr, 0, &n, nullptr);
    CloseHandle(h);
    return done;
}

}

TEST(folder_delete_with_the_way_swapped) {
    auto dir = freshDir(L"fo_way");
    for (auto name : {L"a", L"b", L"c"}) putFile(dir + L"\\base\\top\\" + name + L"\\file", "x"), putFile(dir + L"\\outside\\top\\" + name + L"\\file", "mine");
    Progress p;
    p.step = [&](const std::wstring&, uint64_t done, uint64_t) { if (done == 1) swapFor(dir + L"\\base", dir + L"\\outside"); };
    try { removeTree(dir + L"\\base\\top", p, L"test"); } catch (const Error&) {}
    for (auto name : {L"a", L"b", L"c"}) CHECK(fs::exists(dir + L"\\outside\\top\\" + name + L"\\file"));
}

TEST(folder_delete_when_it_becomes_a_link) {
    auto dir = freshDir(L"fo_link");
    for (auto name : {L"a", L"b", L"c"}) putFile(dir + L"\\top\\" + name + L"\\file", "x"), putFile(dir + L"\\outside\\" + name + L"\\file", "mine");
    Progress p;
    bool turned = false;
    p.step = [&](const std::wstring&, uint64_t done, uint64_t) { if (done == 1) turned = turnIntoLink(dir + L"\\top", dir + L"\\outside"); };
    try { removeTree(dir + L"\\top", p, L"test"); } catch (const Error&) {}
    CHECK(turned);                                        // else this tests nothing
    for (auto name : {L"a", L"b", L"c"}) CHECK(fs::exists(dir + L"\\outside\\" + name + L"\\file"));
}

TEST(folder_staging_with_a_link_put_in) {
    auto dir = freshDir(L"fo_staging");
    const auto outside = dir + L"\\outside";
    Progress p;
    p.step = [&](const std::wstring&, uint64_t done, uint64_t) { if (done == 1) swapFor(dir + L"\\work\\one\\_staging\\Windows", outside); };
    auto fill = [&] { for (auto name : {L"a", L"b", L"c"}) putFile(dir + L"\\work\\one\\_staging\\Windows\\WinSxS\\" + name + L"\\file", "x"), putFile(outside + L"\\WinSxS\\" + name + L"\\file", "mine"); };
    auto safe = [&] { for (auto name : {L"a", L"b", L"c"}) CHECK(fs::exists(outside + L"\\WinSxS\\" + name + L"\\file")); };
    fill();
    { Progress quiet; RepairSource(dir + L"\\work\\one", quiet).dropStaging(&p); }
    safe();
    fs::remove_all(dir + L"\\work");
    fill();
    putFile(dir + L"\\work\\one\\WinSxSForge.temp", "WinSxSForge temporary WinSxS. The program deletes this folder: keep nothing of your own in it.\n");
    try { dropTemp(dir + L"\\work", dir + L"\\work\\one", p); } catch (const Error&) {}
    safe();
}

TEST(folder_delete_what_it_must) {
    auto dir = freshDir(L"fo_all");
    const auto deep = dir + L"\\top\\" + std::wstring(150, L'x') + L"\\" + std::wstring(150, L'y');
    putFile(longPath(deep + L"\\read only"), "x");
    SetFileAttributesW(longPath(deep + L"\\read only").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW(longPath(deep).c_str(), FILE_ATTRIBUTE_READONLY);
    putFile(dir + L"\\outside\\file", "mine");
    link(dir + L"\\top\\link", dir + L"\\outside");
    for (int i = 0; i < 1500; i++) putFile(dir + L"\\top\\many\\a name that fills the buffer " + std::to_wstring(i), "");
    CHECK_NOTHROW((removeTree(dir + L"\\top"), 0));
    CHECK(!fs::exists(dir + L"\\top") && fs::exists(dir + L"\\outside\\file"));
    link(dir + L"\\top", dir + L"\\outside");
    Progress p;
    CHECK_NOTHROW((removeTree(dir + L"\\top", p, L"test"), 0));                 // the link goes, not what is behind it
    CHECK(!fs::exists(dir + L"\\top") && fs::exists(dir + L"\\outside\\file"));
    CHECK_NOTHROW((removeTree(dir + L"\\top"), removeTree(dir + L"\\not\\there"), removeTree(dir + L"\\outside\\file"), 0));
    CHECK(!fs::exists(dir + L"\\outside\\file"));
    putFile(dir + L"\\used\\file", "x");
    HANDLE h = CreateFileW((dir + L"\\used\\file").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(has(message([&] { removeTree(dir + L"\\used"); }), "Cannot delete"));
    CloseHandle(h);
}

struct OldDelete { OldDelete() { posixDelete = false; } ~OldDelete() { posixDelete = true; } };

TEST(folder_delete_as_on_exfat) {                         // there a folder goes only when no handle in it is left
    OldDelete old;
    const auto dir = freshDir(L"fo_exfat"), one = dir + L"\\work\\one";
    Progress p;
    auto fill = [&] {
        SetFileAttributesW((one + L"\\WinSxS\\a\\file").c_str(), FILE_ATTRIBUTE_NORMAL);
        for (auto name : {L"a", L"b", L"c"}) for (auto in : {L"\\WinSxS\\", L"\\_staging\\Windows\\WinSxS\\"}) putFile(one + in + name + L"\\file", "x");
        putFile(one + L"\\more", "x");
        putFile(one + L"\\builds.csv", "x");
        SetFileAttributesW((one + L"\\WinSxS\\a\\file").c_str(), FILE_ATTRIBUTE_READONLY);
    };
    fill();
    CHECK_NOTHROW((removeTree(one), 0));
    CHECK(!fs::exists(one));
    fill();
    CHECK_NOTHROW((removeTree(one, p, L"test", L"builds.csv"), 0));
    CHECK(!fs::exists(one));
    fill();
    p.step = [](const std::wstring&, uint64_t, uint64_t) {};
    { Progress quiet; RepairSource(one, quiet).dropStaging(&p); }
    CHECK(!fs::exists(one + L"\\_staging") && fs::exists(one + L"\\WinSxS\\a\\file"));
    const auto marker = one + L"\\WinSxSForge.temp";
    const std::string mark = "WinSxSForge temporary WinSxS. The program deletes this folder: keep nothing of your own in it.\n";
    auto drop = [&] { return message([&] { dropTemp(dir + L"\\work", one, p); }); };
    for (auto name : {L"", L"\\WinSxS\\b\\file", L"\\more"}) for (bool staging : {true, false}) {           // what another program has open and lets be deleted: its name stays until it is closed
        fill();
        if (!staging) fs::remove_all(one + L"\\_staging");
        putFile(marker, mark);
        if (*name) {
            HANDLE h = CreateFileW((one + name).c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING, 0, nullptr);
            CHECK(has(drop(), "Cannot delete"));
            CHECK(fs::exists(marker) && readFile(marker) == bytes(mark));
            CloseHandle(h);
        }
        CHECK(drop() == "(no Error)");
        CHECK(!fs::exists(one));
        fs::remove_all(one);
    }
}

namespace {

struct Patience { std::chrono::milliseconds old = HeldFolder::retryFor; explicit Patience(int ms) { HeldFolder::retryFor = std::chrono::milliseconds(ms); } ~Patience() { HeldFolder::retryFor = old; } };
// As a virus scanner: has a file open for a while
std::jthread opened(const std::wstring& file, DWORD share, int ms) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    return std::jthread([h, ms] { Sleep(ms); CloseHandle(h); });
}

}

TEST(folder_delete_waits_for_another_program) {
    Patience p10(10000);
    const auto dir = freshDir(L"fo_waits"), top = dir + L"\\top";
    auto fill = [&] { for (auto name : {L"a", L"b", L"c"}) putFile(top + L"\\in\\" + name + L"\\file", "x"); };
    for (bool posix : {true, false}) for (auto name : {L"\\in\\b\\file", L"\\in\\b", L"\\in"}) for (DWORD share : {(DWORD)FILE_SHARE_READ, kShare}) {
        posixDelete = posix;
        fill();
        auto other = opened(top + name, share, 300);
        CHECK(message([&] { removeTree(top); }) == "(no Error)");
        CHECK(!fs::exists(top));
        other.join();
        fs::remove_all(top);
    }
    posixDelete = true;
    fill();
    HeldFolder held(top);                                 // what comes while it is deleted goes too
    held.remove(L"in");
    putFile(top + L"\\late\\file", "x");
    CHECK(message([&] { held.remove(); }) == "(no Error)" && !fs::exists(top));
}

TEST(folder_delete_gives_up) {
    Patience p300(300);
    const auto dir = freshDir(L"fo_gives_up"), top = dir + L"\\top";
    for (auto name : {L"a", L"b", L"c"}) putFile(top + L"\\in\\" + name + L"\\file", "x");
    HANDLE h = CreateFileW((top + L"\\in\\b\\file").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const auto begun = GetTickCount64();
    const auto text = message([&] { removeTree(top); });
    const auto took = GetTickCount64() - begun;
    CHECK(took >= 300 && took < 5000);
    CHECK(has(text, "Cannot delete") && has(text, "in\\b\\file") && has(text, ". It is open in ") && !text.ends_with("."));       // the others put more behind it
    CloseHandle(h);
}

TEST(folder_delete_waits_for_the_folder_itself) {        // that another program has open in a way that lets nobody delete it
    Patience p10(10000);
    const auto work = freshDir(L"fo_top"), one = work + L"\\one";
    Progress p;
    auto fill = [&] { putFile(one + L"\\WinSxSForge.temp", "WinSxSForge temporary WinSxS. The program deletes this folder: keep nothing of your own in it.\n"); putFile(one + L"\\WinSxS\\a\\file", "x"); };
    for (auto& drop : std::vector<std::function<void()>>{[&] { removeTree(one); }, [&] { removeTree(one, p, L"test"); }, [&] { dropTemp(work, one, p); }}) {
        fill();
        auto other = opened(one, FILE_SHARE_READ | FILE_SHARE_WRITE, 300);
        CHECK(message(drop) == "(no Error)" && !fs::exists(one));
        other.join();
        fs::remove_all(one);
    }
    fill();
    auto other = opened(one, FILE_SHARE_READ | FILE_SHARE_WRITE, 1500);
    auto begun = GetTickCount64();
    CHECK(has(message([&] { removeTree(one, false); }), "Cannot delete") && GetTickCount64() - begun < 500);          // old folders in %TEMP% are not waited for
    std::jthread user([&] { Sleep(300); p.cancel = true; });
    CHECK_THROWS_AS(dropTemp(work, one, p), Cancelled);
    other.join();
    p.cancel = false;
    HeldFolder::retryFor = std::chrono::milliseconds(300);
    wchar_t line[] = L"ping.exe -n 30 127.0.0.1";       // a program that is in the folder, as a console can be
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION ping{};
    CHECK(CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, one.c_str(), &start, &ping));
    for (int i = 0; i < 100; i++, Sleep(50)) {            // until it is there
        HANDLE h = CreateFileW(one.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) break;
        CloseHandle(h);
    }
    begun = GetTickCount64();
    const auto text = message([&] { removeTree(one); });
    CHECK(GetTickCount64() - begun >= 300 && has(text, "Cannot delete") && (has(text, "It is open in PING.EXE") || has(text, "It is open in ping.exe")));
    TerminateProcess(ping.hProcess, 0);
    WaitForSingleObject(ping.hProcess, 5000);
    CloseHandle(ping.hThread);
    CloseHandle(ping.hProcess);
}

TEST(folder_delete_can_be_cancelled_while_it_waits) {
    Patience p10(10000);
    const auto work = freshDir(L"fo_cancel"), one = work + L"\\one";
    putFile(one + L"\\WinSxSForge.temp", "WinSxSForge temporary WinSxS. The program deletes this folder: keep nothing of your own in it.\n");
    putFile(one + L"\\WinSxS\\a\\file", "x");
    HANDLE h = CreateFileW((one + L"\\WinSxS\\a\\file").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    Progress p;
    const auto begun = GetTickCount64();
    std::jthread user([&] { Sleep(300); p.cancel = true; });
    CHECK_THROWS_AS(dropTemp(work, one, p), Cancelled);
    CHECK(GetTickCount64() - begun < 5000 && fs::exists(one + L"\\WinSxSForge.temp"));      // still known as ours
    CloseHandle(h);
}

// ---------------------------------------------------------------- Rights

namespace {

struct Rights { bool changed = false, guarded = false; std::set<std::wstring> hand; };     // changed: all users of the PC may change it. hand: whom an entry names that was set by hand
Rights rightsOf(const std::wstring& path) {
    Rights r;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR s = nullptr;
    CHECK(!GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &s));
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision;
    GetSecurityDescriptorControl(s, &control, &revision);
    r.guarded = control & SE_DACL_PROTECTED;
    for (DWORD i = 0; acl && i < acl->AceCount; i++) {
        void* p;
        GetAce(acl, i, &p);
        auto& ace = *(ACCESS_ALLOWED_ACE*)p;
        LPWSTR sid = nullptr;
        ConvertSidToStringSidW(&ace.SidStart, &sid);
        const std::wstring who = sid;
        LocalFree(sid);
        if (!(ace.Header.AceFlags & INHERITED_ACE)) r.hand.insert(who);
        if (ace.Header.AceType == ACCESS_ALLOWED_ACE_TYPE && (who == L"S-1-5-11" || who == L"S-1-5-32-545") && (ace.Mask & (FILE_WRITE_DATA | DELETE | WRITE_DAC))) r.changed = true;
    }
    LocalFree(s);
    return r;
}
void icacls(const std::wstring& path, const std::wstring& what) { CHECK(_wsystem((L"icacls \"" + path + L"\" " + what + L" >nul").c_str()) == 0); }

// The newer way to rename, which can do more with what is open
bool renamed(const std::wstring& from, const std::wstring& to) {
    std::vector<uint64_t> data((sizeof(FILE_RENAME_INFO) + to.size() * 2) / 8 + 1);
    auto& info = *(FILE_RENAME_INFO*)data.data();
    info.Flags = FILE_RENAME_FLAG_POSIX_SEMANTICS | FILE_RENAME_FLAG_REPLACE_IF_EXISTS;
    info.FileNameLength = (DWORD)to.size() * 2;
    memcpy(info.FileName, to.data(), to.size() * 2);
    HANDLE h = CreateFileW(from.c_str(), DELETE | SYNCHRONIZE, kShare, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const bool done = SetFileInformationByHandle(h, FileRenameInfoEx, data.data(), (DWORD)(data.size() * 8));
    CloseHandle(h);
    return done;
}

// As at the top of a disk: whatever is made in it can be changed by all users of the PC
std::wstring openTop(const wchar_t* name) {
    auto dir = freshDir(name);
    icacls(dir, L"/grant *S-1-5-11:(OI)(CI)M");
    return dir;
}

}

TEST(folder_rights_of_a_new_one) {
    const auto dir = openTop(L"fo_new"), own = dir + L"\\Temp\\WinSxSForge";
    Progress p;
    auto held = guardFolder(own, p);
    putFile(own + L"\\Downloads\\a.msu", "x");
    CHECK(rightsOf(dir + L"\\Temp").changed && rightsOf(own).guarded && !rightsOf(own).changed && !rightsOf(own + L"\\Downloads").changed && !rightsOf(own + L"\\Downloads\\a.msu").changed);
    CHECK(readFile(own + L"\\Downloads\\a.msu") == bytes("x"));
    std::error_code ec;
    fs::rename(dir + L"\\Temp", dir + L"\\Other", ec);    // the folder above it stays open to all, so it must not be moved away
    CHECK(ec && fs::exists(own));
    CHECK(!renamed(dir + L"\\Temp", dir + L"\\Other") && fs::exists(own));
    held.reset();
    CHECK(renamed(dir + L"\\Temp", dir + L"\\Other"));    // so it was the handle that prevented it
}

TEST(folder_rights_behind_a_link) {
    Progress p;
    const auto dir = openTop(L"fo_behind");
    fs::create_directories(dir + L"\\real\\Long folder name");
    link(dir + L"\\Temp", dir + L"\\real");
    CHECK(has(message([&] { guardFolder(dir + L"\\Temp\\WinSxSForge", p); }), "Settings"));
    CHECK(has(message([&] { guardFolder(dir + L"\\Temp\\Long folder name\\WinSxSForge", p); }), "link"));
    // The same folder in other words is none
    auto other = dir + L"\\REAL\\long FOLDER name\\WinSxSForge";
    CHECK(message([&] { CHECK(guardFolder(other, p)); }) == "(no Error)");
    wchar_t programs[MAX_PATH], brief[MAX_PATH] = L"";    // Windows has a short name for it also where new folders get none. Nothing is changed there
    GetEnvironmentVariableW(L"ProgramFiles", programs, MAX_PATH);
    GetShortPathNameW(programs, brief, MAX_PATH);
    if (wcschr(brief, L'~')) CHECK(has(message([&] { guardFolder(brief, p); }), "belongs to another user of this PC"));
    else printf("  no short names on this drive, so they are not tested\n");
}

TEST(folder_rights_are_repaired_once) {
    const auto dir = openTop(L"fo_repair"), own = dir + L"\\WinSxSForge", outside = dir + L"\\outside";
    for (int i = 0; i < 20; i++) putFile(own + L"\\Work\\" + std::to_wstring(i) + L"\\deep\\file", "x");
    putFile(outside + L"\\file", "mine");
    link(own + L"\\Work\\link", outside);
    putFile(own + L"\\WIM\\shared.wim", "x");
    icacls(own + L"\\WIM\\shared.wim", L"/grant *S-1-1-0:R");                  // by hand: stays
    putFile(own + L"\\chosen\\file", "x");
    icacls(own + L"\\chosen", L"/inheritance:d");         // so does this
    icacls(own, L"/grant *S-1-5-7:(OI)(CI)R");
    CHECK(rightsOf(own + L"\\Work\\7\\deep\\file").changed);

    Progress p;
    p.step = [&](const std::wstring&, uint64_t done, uint64_t) { if (done == 10) p.cancel = true; };
    CHECK_THROWS_AS(guardFolder(own, p), Cancelled);
    CHECK(!rightsOf(own).guarded);                        // so it is known that something is left
    p.cancel = false;
    uint64_t steps = 0;
    p.step = [&](const std::wstring& what, uint64_t done, uint64_t) { CHECK(what == kRights); steps = done; };
    std::vector<std::wstring> lines;
    p.log = [&](const std::wstring& line) { lines.push_back(line); };
    guardFolder(own, p);
    CHECK(steps == 65 && lines.size() == 1 && rightsOf(own).guarded);
    CHECK(lines.size() == 1 && lines[0].find(L"set by hand stay") != std::wstring::npos && lines[0].find(L"any more") == std::wstring::npos);                       // others can still change chosen
    size_t open = 0;
    for (auto& e : fs::recursive_directory_iterator(own)) if (!e.path().wstring().starts_with(own + L"\\chosen") && !e.path().wstring().ends_with(L"\\link")) open += rightsOf(e.path().wstring()).changed;
    CHECK(!open && !rightsOf(own).changed && rightsOf(own + L"\\chosen").changed && rightsOf(own + L"\\chosen").guarded && rightsOf(outside + L"\\file").changed && rightsOf(outside).changed);
    CHECK(rightsOf(own + L"\\WIM\\shared.wim").hand == std::set<std::wstring>{L"S-1-1-0"} && rightsOf(own).hand.contains(L"S-1-5-7") && rightsOf(own + L"\\Work\\3\\deep\\file").hand.empty());
    putFile(own + L"\\Work\\later", "x");
    CHECK(!rightsOf(own + L"\\Work\\later").changed && readFile(own + L"\\Work\\3\\deep\\file") == bytes("x"));

    icacls(own, L"/grant *S-1-5-11:(OI)(CI)M");           // set on purpose later: stays
    steps = 0;
    guardFolder(own, p);
    CHECK(!steps && rightsOf(own).changed);
}

TEST(folder_rights_say_what_is_true) {
    const auto dir = openTop(L"fo_true");
    auto said = [&](const wchar_t* name, auto prepare) {
        const auto own = dir + L"\\" + name;
        putFile(own + L"\\Work\\file", "x");
        prepare(own);
        std::wstring all;
        Progress p;
        p.log = [&](const std::wstring& line) { all += line; };
        guardFolder(own, p);
        return all.find(L"not change it any more") != all.npos;
    };
    CHECK(said(L"clean", [](auto&) {}));
    CHECK(said(L"reads", [](auto& own) { icacls(own + L"\\Work\\file", L"/grant *S-1-1-0:RX"); }));
    CHECK(!said(L"file", [](auto& own) { icacls(own + L"\\Work\\file", L"/grant *S-1-1-0:M"); }));
    CHECK(!said(L"itself", [](auto& own) { icacls(own, L"/grant *S-1-5-11:(OI)(CI)M"); }));
    CHECK(!said(L"guarded", [](auto& own) { icacls(own + L"\\Work", L"/inheritance:d"); }));
}

TEST(folder_rights_that_refuse) {
    Progress p;
    wchar_t programs[MAX_PATH];
    GetEnvironmentVariableW(L"ProgramFiles", programs, MAX_PATH);
    CHECK(has(message([&] { guardFolder(programs, p); }), "belongs to another user of this PC"));       // to the installer of Windows
    const auto dir = openTop(L"fo_refuse");
    fs::create_directories(dir + L"\\theirs");
    icacls(dir + L"\\theirs", L"/inheritance:r /grant *S-1-5-32-545:(OI)(CI)RX");
    CHECK(has(message([&] { guardFolder(dir + L"\\theirs", p); }), "Settings"));
    icacls(dir + L"\\theirs", L"/reset");
    fs::create_directories(dir + L"\\real");
    link(dir + L"\\link", dir + L"\\real");
    CHECK_NOTHROW(guardFolder(dir + L"\\link", p));
    CHECK(rightsOf(dir + L"\\real").changed && !rightsOf(dir + L"\\real").guarded);
}

TEST(folder_rights_of_very_many) {                        // several threads
    const auto dir = openTop(L"fo_many"), own = dir + L"\\WinSxSForge";
    for (int i = 0; i < 700; i++) for (auto name : {L"a", L"b", L"c", L"d"}) putFile(own + L"\\WinSxS\\" + std::to_wstring(i) + L"\\" + name, "");
    Progress p;
    std::vector<std::wstring> lines;
    p.log = [&](const std::wstring& line) { lines.push_back(line); };
    p.step = [&](const std::wstring&, uint64_t done, uint64_t total) { if (total && done == total / 2) p.cancel = true; };
    CHECK_THROWS_AS(guardFolder(own, p), Cancelled);
    CHECK(!rightsOf(own).guarded && lines.empty());
    p.cancel = false;
    p.step = {};
    guardFolder(own, p);
    size_t open = 0;
    for (auto& e : fs::recursive_directory_iterator(own)) open += rightsOf(e.path().wstring()).changed;
    CHECK(!open && lines.size() == 1 && lines[0].ends_with(L"in it: 3501") && rightsOf(own).guarded);
}
