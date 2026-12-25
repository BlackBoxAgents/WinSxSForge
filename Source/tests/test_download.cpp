#include "fakes.h"
#include "download.h"
#include <windows.h>
#include <filesystem>
using namespace forge;

TEST(download_hosts) {
    CHECK(checkedUrl(L"http://catalog.s.download.windowsupdate.com/d/a.msu") == L"https://catalog.s.download.windowsupdate.com/d/a.msu");
    CHECK(checkedUrl(L"HTTPS://Catalog.SF.dl.Delivery.MP.Microsoft.com/x/a.msu?q=1") == L"https://catalog.sf.dl.delivery.mp.microsoft.com/x/a.msu?q=1");
    CHECK_NOTHROW(checkedUrl(L"https://catalog.sf.dl.delivery.mp.microsoft.com/x/a.msu"));
    CHECK_NOTHROW(checkedUrl(L"https://catalog.sf.dl.delivery.mp.microsoft.com:443/x/a.msu"));
    for (auto u : {L"https://example.com/a.msu", L"https://delivery.mp.microsoft.com.example.com/a.msu", L"file:///c:/a.msu",
                   L"https://catalog.sf.dl.delivery.mp.microsoft.com@evil.com/a.msu", L"https://good:pw@x.delivery.mp.microsoft.com/a.msu",
                   L"https://x.delivery.mp.microsoft.com:8443/a.msu", L"https://delivery.mp.microsoft.com/a.msu",
                   L"https://evil.com\\@x.delivery.mp.microsoft.com/a.msu", L"ftp://x.delivery.mp.microsoft.com/a.msu", L""})
        CHECK_THROWS(checkedUrl(u));
}

TEST(download_hash) {
    auto abc = std::filesystem::temp_directory_path() / L"forge_abc.txt";
    writeFile(abc.wstring(), std::vector<uint8_t>{'a', 'b', 'c'});
    Progress p;
    CatalogFile f; f.sha256 = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    CHECK(hasRightHash(abc.wstring(), f, p));
    f.sha256 = "00" + f.sha256.substr(2);
    CHECK(!hasRightHash(abc.wstring(), f, p));
    f.sha256 = ""; f.sha1 = "A9993E364706816ABA3E25717850C26C9CD0D89D";
    CHECK(hasRightHash(abc.wstring(), f, p));
    uint64_t read = 0; p.step = [&](const std::wstring&, uint64_t done, uint64_t) { read = done; };
    CHECK(hasRightHash(abc.wstring(), f, p) && read == 3);
    p.cancel = true; CHECK_THROWS_AS(hasRightHash(abc.wstring(), f, p), Cancelled); p.cancel = false;
    f.sha1 = "";
    CHECK_THROWS(hasRightHash(abc.wstring(), f, p));    // no hash at all: refuse
    std::filesystem::remove(abc);
}

TEST(download_file_name) {   // a name from a page must stay inside the folder; refused before any network use
    Progress p;
    CatalogFile f; f.url = L"https://x.delivery.mp.microsoft.com/a.msu"; f.sha256 = "AA";
    for (auto n : {L"..\\a.msu", L"a\\b.msu", L"C:a.msu", L""}) { f.name = n; CHECK_THROWS(download(f, L"C:\\ForgeTest\\none", p)); }
}

TEST(download_no_hash_refused_first) {   // before any folder or job exists; cancel is set only so a failing build cannot wait on the network
    auto dir = std::filesystem::temp_directory_path() / L"forge_nohash";
    std::filesystem::remove_all(dir);
    Progress p; p.cancel = true;
    CatalogFile f; f.url = L"https://forge-test.delivery.mp.microsoft.com/a.msu"; f.name = L"forge-nohash-test.msu";
    CHECK_THROWS(download(f, dir.wstring(), p));
    CHECK(!std::filesystem::exists(dir));
}

TEST(download_same_transfer) {
    auto u = L"https://a.delivery.mp.microsoft.com/x/a.msu";
    CHECK(isSameTransfer(u, L"C:\\P\\a.msu", u, L"C:\\P\\a.msu"));
    CHECK(isSameTransfer(u, L"c:\\p\\A.MSU", u, L"C:\\P\\a.msu"));
    CHECK(!isSameTransfer(u, L"C:\\Q\\a.msu", u, L"C:\\P\\a.msu"));
    CHECK(!isSameTransfer(L"https://a.delivery.mp.microsoft.com/y/a.msu", L"C:\\P\\a.msu", u, L"C:\\P\\a.msu"));
}

TEST(download_damaged_file) {
    auto path = (std::filesystem::temp_directory_path() / L"forge_damaged.msu").wstring();
    writeFile(path, std::vector<uint8_t>{'a', 'b', 'c'});
    CatalogFile f; f.name = L"forge_damaged.msu"; f.sha256 = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    Progress p; std::wstring logged; p.log = [&](const std::wstring& s) { logged += s; };
    CHECK(existingFileIsGood(path, f, p));
    CHECK(logged.empty());
    f.sha256 = "00" + f.sha256.substr(2);
    CHECK(!existingFileIsGood(path, f, p));
    CHECK(!std::filesystem::exists(path));
    CHECK(logged.find(L"damaged") != logged.npos);
    CHECK(!existingFileIsGood(path, f, p));   // nothing there
    writeFile(path, std::vector<uint8_t>{'x'});
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);   // delete denied while open
    CHECK_THROWS(existingFileIsGood(path, f, p));
    CloseHandle(h);
    std::filesystem::remove(path);
}

// Windows words its own messages in the code page of the PC, the window expects UTF-8: a path in them came out garbled
TEST(download_error_paths) {
    auto dir = freshDir(L"download_paths"), file = dir + L"\\D\u00e4tei \u65e5.msu";
    putFile(file, "x");
    CatalogFile f; f.url = L"https://forge-test.delivery.mp.microsoft.com/a.msu"; f.name = L"forge-paths-test.msu"; f.sha256 = "AA";
    Progress p; p.cancel = true;                          // cancel: only so that a failing build cannot wait on the network
    CHECK(has(message([&] { download(f, file + L"\\sub", p); }), utf8(file).c_str()));                // a file is where the folder should be
    p.cancel = false;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    auto m = message([&] { existingFileIsGood(file, f, p); });
    CloseHandle(h);
    CHECK(has(m, utf8(file).c_str()) && has(m, "(Windows error 32)"));
    SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(!existingFileIsGood(file, f, p) && !std::filesystem::exists(file));                         // a read-only one goes too
}
