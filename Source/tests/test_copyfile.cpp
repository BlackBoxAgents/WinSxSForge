#include "fakes.h"
#include "copyfile.h"
#include "source.h"
#include <windows.h>
#include <set>
using namespace forge;
namespace fs = std::filesystem;

namespace {

struct Copy {
    std::wstring dir, from, to, target;
    Progress p;
    explicit Copy(const wchar_t* name) : dir(freshDir(name)), from(dir + L"\\from\\WinSxS_26H2_Pro_12-26.wim"), to(dir + L"\\to"), target(to + L"\\WinSxS_26H2_Pro_12-26.wim") {
        std::string data(5000001, 0);                     // more than one round, and not a multiple of a sector
        for (size_t i = 0; i < data.size(); i++) data[i] = (char)(i * 7 + i / 1000);
        putFile(from, data);
        putFile(target, "old");
    }
    bool untouched() const { return readFile(target) == bytes("old") && onlyTarget(); }
    bool onlyTarget() const { size_t n = 0; for (auto& e : fs::directory_iterator(to)) { (void)e; n++; } return n == 1; }
    std::string failure() { return message([&] { copyChecked(from, to, p); }); }
};

}

TEST(copy_is_equal) {
    Copy c(L"copy_equal");
    std::set<std::wstring> steps;
    c.p.step = [&](const std::wstring& what, uint64_t done, uint64_t total) { steps.insert(what); CHECK(done <= total); };
    SetFileAttributesW(c.from.c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(copyChecked(c.from, c.to, c.p) == c.target && sha256File(c.target) == sha256File(c.from) && c.onlyTarget() && steps.size() == 2);
    CHECK(copyChecked(c.from, c.to + L"\\", c.p) == c.target && c.onlyTarget());           // again, over a finished one
    SetFileAttributesW(c.from.c_str(), FILE_ATTRIBUTE_NORMAL);
    c.p.step = {};
    CHECK(copyChecked(c.from, c.dir + L"\\new\\" + std::wstring(120, L'x') + L"\\" + std::wstring(120, L'y'), c.p).ends_with(L"y\\WinSxS_26H2_Pro_12-26.wim"));
    CHECK_NOTHROW((makeDirs(fs::path(c.dir).root_path().wstring()), 0));          // the top of a USB drive
    putFile(c.dir + L"\\empty.wim", "");
    CHECK(fs::file_size(copyChecked(c.dir + L"\\empty.wim", c.to, c.p)) == 0);
}

TEST(copy_damaged_on_the_way) {
    Copy c(L"copy_damaged");
    for (int64_t at : {0ll, 4999999ll}) {
        Fault f([&](const std::wstring& point) {
            if (point != L"copied") return;
            auto data = readFile(c.target + kPart);
            data[(size_t)at] ^= 1;
            writeFile(c.target + kPart, data);
        });
        CHECK(has(c.failure(), "not the same") && c.untouched());
    }
    Fault f([&](const std::wstring& point) { if (point == L"copied") fs::resize_file(c.target + kPart, 4096); });
    CHECK(has(c.failure(), "not the same") && c.untouched());
}

TEST(copy_cancel_leaves_nothing) {
    Copy c(L"copy_cancel");
    std::set<std::wstring> steps;
    c.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { steps.insert(what); };
    copyChecked(c.from, c.dir + L"\\other", c.p);
    CHECK(steps.size() == 2);
    for (auto& at : steps) {
        c.p.cancel = false;
        c.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == at) c.p.cancel = true; };
        CHECK_THROWS_AS(copyChecked(c.from, c.to, c.p), Cancelled);
        CHECK(c.untouched());
    }
    c.p.step = [](const std::wstring&, uint64_t, uint64_t) { throw Error("from the window"); };              // must not go through Windows' own code
    c.p.cancel = false;
    CHECK(has(c.failure(), "from the window") && c.untouched());
}

TEST(copy_makes_no_folder_on_another_drive) {
    Copy c(L"copy_other_drive");
    CHECK(has(message([&] { copyChecked(c.from, c.dir + L"\\new\\sub", c.p, true, [] { throw Error("another drive"); }); }), "another drive") && !fs::exists(c.dir + L"\\new"));
}
TEST(copy_refused) {
    Copy c(L"copy_refused");
    CHECK(has(message([&] { copyChecked(c.from, c.dir + L"\\from", c.p); }), "already in this folder") && fs::file_size(c.from) == 5000001);
    CHECK(_wsystem((L"mklink /J \"" + c.dir + L"\\link\" \"" + c.dir + L"\\from\" >nul").c_str()) == 0);
    CHECK(has(message([&] { copyChecked(c.from, c.dir + L"\\link", c.p); }), "already in this folder") && fs::file_size(c.from) == 5000001);
    fs::remove(c.dir + L"\\link");
    CHECK(message([&] { copyChecked(c.dir + L"\\missing.wim", c.to, c.p); }) != "(no Error)" && c.untouched());
    HANDLE h = CreateFileW(c.target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);        // a PC reads the old one
    CHECK(has(c.failure(), "in use") && c.untouched());
    CloseHandle(h);
}

TEST(copy_problem) {
    const uint64_t gb = 1ull << 30;
    CHECK(copyProblem(L"NTFS", 6 * gb, 7 * gb).empty() && copyProblem(L"exFAT", 6 * gb, 7 * gb).empty() && copyProblem(L"", 6 * gb, 7 * gb).empty());
    CHECK(has(copyProblem(L"FAT32", 6 * gb, 7 * gb), "FAT32") && has(copyProblem(L"FAT32", 6 * gb, 7 * gb), "NTFS"));
    CHECK(!copyProblem(L"FAT32", 4 * gb, 7 * gb).empty() && copyProblem(L"FAT32", 4 * gb - 1, 7 * gb).empty());
    CHECK(has(copyProblem(L"NTFS", 6 * gb, 5 * gb), "6.0 GB needed, 5.0 GB free"));
    wchar_t windows[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    CHECK(fileSystemOf(windows) == L"NTFS");
    CHECK(fileSystemOf(std::wstring(windows) + L"\\not there") == L"NTFS");
    wchar_t missing[] = L"A:\\x";
    while (missing[0] < L'Z' && GetLogicalDrives() & 1 << (missing[0] - L'A')) missing[0]++;
    CHECK(fileSystemOf(missing).empty());
}

TEST(copy_who_may_change_a_new_folder_of_a_drive) {       // E:\\RepairWim that is not there yet: the drive counts
    auto dir = freshDir(L"copy_who_drive");
    CHECK(_wsystem((L"icacls \"" + dir + L"\" /grant *S-1-1-0:(OI)(CI)M >nul").c_str()) == 0);
    wchar_t drive[] = L"Z:";
    while (drive[0] > L'D' && GetLogicalDrives() & 1 << (drive[0] - L'A')) drive[0]--;
    CHECK(DefineDosDeviceW(0, drive, dir.c_str()));
    CHECK(whoMayChange(std::wstring(drive) + L"\\") == L"Everyone" && whoMayChange(std::wstring(drive) + L"\\RepairWim") == L"Everyone" && whoMayChange(std::wstring(drive) + L"\\Backup\\RepairWim") == L"Everyone");
    CHECK(DefineDosDeviceW(DDD_REMOVE_DEFINITION, drive, nullptr));
}

TEST(copy_who_may_change_the_target) {
    auto dir = freshDir(L"copy_who");
    auto icacls = [&](const std::wstring& what) { CHECK(_wsystem((L"icacls \"" + dir + L"\" " + what + L" >nul").c_str()) == 0); };
    CHECK(whoMayChange(dir).empty() && whoMayChange(dir + L"\\not\\there\\yet").empty());
    icacls(L"/grant *S-1-1-0:(OI)(CI)RX *S-1-5-11:(OI)(CI)M");                 // Everyone may read, all users of the PC may change: as Windows sets up a disk
    CHECK(whoMayChange(dir).empty());
    CHECK(whoMayChange(dir, true) == L"Authenticated Users");                  // on a share, any domain user modifying the WIM is a risk
    icacls(L"/grant *S-1-5-32-545:(OI)(CI)M");                                 // BUILTIN\Users
    CHECK(whoMayChange(dir).empty());
    CHECK(whoMayChange(dir, true) == L"Authenticated Users and Users");
    icacls(L"/remove:g *S-1-5-32-545");
    icacls(L"/grant *S-1-5-7:(OI)(IO)W");                 // only what is made in it
    CHECK(whoMayChange(dir) == L"Anonymous");
    icacls(L"/grant *S-1-1-0:(OI)(CI)M");
    CHECK(whoMayChange(dir) == L"Everyone and Anonymous" && whoMayChange(dir + L"\\not\\there") == L"Everyone and Anonymous");
    icacls(L"/remove:g *S-1-5-7");
    putFile(dir + L"\\sub\\x", "x");
    CHECK(whoMayChange(dir + L"\\sub") == L"Everyone" && whoMayChange(L"Q:\\none").empty());
    CHECK(_wsystem((L"icacls \"" + dir + L"\\sub\" /deny *S-1-1-0:(OI)(CI)M >nul").c_str()) == 0);
    CHECK(whoMayChange(dir + L"\\sub").empty());          // a deny wins
    CHECK(_wsystem((L"icacls \"" + dir + L"\\sub\" /remove:d *S-1-1-0 >nul").c_str()) == 0);         // else it cannot be deleted
}
