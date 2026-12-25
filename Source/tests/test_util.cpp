#include "test.h"
#include "util.h"
#include <windows.h>
#include <cstdio>
#include <filesystem>
using namespace forge;

TEST(long_paths) {
    CHECK(longPath(L"C:\\a") == L"\\\\?\\C:\\a");
    CHECK(longPath(L"\\\\srv\\s\\a") == L"\\\\?\\UNC\\srv\\s\\a");
    CHECK(longPath(L"\\\\?\\C:\\a") == L"\\\\?\\C:\\a");
    CHECK(longPath(L"\\\\?\\UNC\\srv\\s") == L"\\\\?\\UNC\\srv\\s");
}
TEST(volume_of) {
    auto dir = freshDir(L"volume_of");
    CHECK(volumeOf(dir) == dir.substr(0, 3) && volumeOf(dir + L"\\not\\there") == dir.substr(0, 3));
}

TEST(safe_relative) {
    CHECK(isSafeRelative(L"n\\a\\b.dll")); CHECK(isSafeRelative(L"a..b\\c"));
    for (auto p : {L"", L"..", L"..\\x", L"a\\..\\..\\x", L"C:\\x", L"\\x", L"a:b", L"a/../x"}) CHECK(!isSafeRelative(p));
    CHECK(!isSafeRelative(std::wstring_view(L"a\0b", 3)));              // Windows would stop reading the path there
}
TEST(hashes) {
    CHECK(sha256({}) == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855");
    CHECK(base64ToHex("EmN7Z5BaTWAaKA+TGiHZWSKKRmatZ1O+7sqxL5P/xSQ=") ==
          "12637B67905A4D601A280F931A21D959228A4666AD6753BEEECAB12F93FFC524");   // KB5143579, as in builds.csv
    CHECK(base64ToHex("not base64!") == "");
}
TEST(files) {
    auto path = (std::filesystem::temp_directory_path() / L"forge_test_files.bin").wstring();
    std::vector<uint8_t> abc = {'a', 'b', 'c'};
    writeFile(path, abc);
    CHECK(readFile(path) == abc);
    CHECK(sha256File(path) == sha256(abc));
    CHECK(sha1File(path) == "A9993E364706816ABA3E25717850C26C9CD0D89D");
    std::vector<uint8_t> dcn = {'D', 'C', 'N', 1, 0};
    writeFile(path, dcn);
    CHECK(isCompressed(path));
    writeFile(path, abc);
    CHECK(!isCompressed(path));
    Progress p; p.cancel = true;
    CHECK_THROWS_AS(sha256File(path, &p), Cancelled);
    std::filesystem::remove(path);
    CHECK_THROWS(readFile(path));
}
TEST(error_text_names_a_held_file) {
    for (unsigned long code : {32ul, 33ul}) {
        auto m = errorText("Cannot open", L"D:\\RS\\builds.csv", code);
        CHECK(m.find("another program") != m.npos && m.find("(Windows error " + std::to_string(code) + ")") != m.npos);
    }
    CHECK(errorText("Cannot open", L"D:\\x", 5) == "Cannot open D:\\x (Windows error 5)");
}

TEST(utf8_round_trip) {
    CHECK(utf8(L"h\u00e9llo") == "h\xC3\xA9llo");
    CHECK(wide("h\xC3\xA9llo") == L"h\u00e9llo");
}

TEST(util_who_has_a_file_open) {
    auto dir = freshDir(L"util_who");
    putFile(dir + L"\\a.txt", "a"); putFile(dir + L"\\sub\\deep\\b.txt", "b");
    CHECK(usedBy({dir, dir + L"\\a.txt", dir + L"\\none"}).empty() && usedBy({}).empty());
    HANDLE h = CreateFileW((dir + L"\\sub\\deep\\b.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(usedBy({dir}).find(L"forge_tests") != std::wstring::npos);           // a folder: by the files in it
    CHECK(usedBy({dir + L"\\a.txt"}).empty() && usedBy({longPath(dir + L"\\sub\\deep\\b.txt")}).find(L"forge_tests") != std::wstring::npos);
    CloseHandle(h);
}
