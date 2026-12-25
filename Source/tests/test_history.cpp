#include "fakes.h"
#include "history.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
using namespace forge;
namespace fs = std::filesystem;

static const wchar_t* kComponent = L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef";
static const wchar_t* kLoadedId = L"0x171878d2d742c29d101440d36e39e9c9/1";

static std::wstring rootWithFixture(const wchar_t* name) {
    auto root = freshDir(name);
    fs::create_directories(root + L"\\WinSxS\\" + kComponent);
    fs::copy_file(std::wstring(wide(FIXTURE_DIR)) + L"\\builds.csv", root + L"\\builds.csv");
    return root;
}
static std::wstring listed(const std::wstring& name) { return L"amd64_" + name + L"_1_10.0.26100.1_none_0123456789abcdef"; }
static Row sample(const wchar_t* build, const wchar_t* id, uint64_t added, uint64_t skipped) {
    return {build, L"Professional", L"2026-12-16 10:00", added, 2, skipped, L"1.5", L"D:\\a.iso", id};
}

TEST(history_roundtrip) {
    History h(rootWithFixture(L"history_roundtrip"));
    auto rows = h.rows();
    CHECK(rows.size() == 22);
    CHECK(rows[0].build == L"26200.9168" && rows[0].edition == L"Professional" && rows[0].loaded == L"2026-12-15 07:31");
    CHECK(rows[0].added == 85329 && rows[0].replaced == 0 && rows[0].skipped == 0 && rows[0].gb == L"10.61");
    CHECK(rows[0].source == L"C:\\Users\\owner\\ISO\\EIP_ImageMaker_25H2_SB2023.iso" && rows[0].id == L"0xb6c139ee0b57fa4a8b6cf8699a7e7c59/1");
    CHECK(rows[1].source.starts_with(L"C:\\Users\\owner\\Downloads\\"));
    CHECK(rows[21].build == L"10.0.9363.1" && rows[21].gb == L"0" && rows[21].skipped == 0);
    CHECK(rows[19].skipped == 64 && rows[19].gb == L"0.44");
    // 64 skipped, and later rows added files: worth another try
    CHECK(!h.isLoaded(L"12637B67905A4D601A280F931A21D959228A4666AD6753BEEECAB12F93FFC524"));
    CHECK(h.isLoaded(kLoadedId, L"26300.10248"));
    CHECK(h.isLoaded(L"0X171878D2D742C29D101440D36E39E9C9/1"));
    CHECK(!h.isLoaded(kLoadedId, L"26200.1"));
    CHECK(!h.isLoaded(L"nobody"));
    CHECK(h.componentsOf(rows[0]).names.empty());    // loaded by the script: no list
}

TEST(history_add) {
    auto root = rootWithFixture(L"history_add");
    History h(root);
    Row r = sample(L"26100.1", L"0xabc/2", 7, 3);
    r.source = L"D:\\a \"b\", c.iso";
    h.add(r, {listed(L"comp_one"), listed(L"comp_two")});
    auto rows = h.rows();
    CHECK(rows.size() == 23);
    CHECK(rows.back().source == r.source && rows.back().skipped == 3 && rows.back().gb == L"1.5");
    CHECK(h.componentsOf(rows.back()).names == (std::vector<std::wstring>{listed(L"comp_one"), listed(L"comp_two")}));
    auto bytes = readFile(root + L"\\builds.csv");
    CHECK(bytes.size() > 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF);
    std::string text(bytes.begin() + 3, bytes.end());
    CHECK(text.starts_with("\"Build\",\"Edition\",\"Loaded\",\"FilesAdded\",\"FilesReplaced\",\"FilesSkipped\",\"GB\",\"Source\",\"ImageId\"\r\n"));
    CHECK(text.find("\"D:\\a \"\"b\"\", c.iso\"") != text.npos);
    CHECK(fs::exists(root + L"\\builds\\0xabc_2.txt"));
    CHECK(h.isLoaded(L"0xabc/2"));                     // skipped, but nothing added after it
    h.add(sample(L"26100.2", L"0xdef/1", 5, 0), {});
    CHECK(!h.isLoaded(L"0xabc/2"));                    // now something was added after it
    CHECK(h.componentsOf(h.rows().back()).names.empty() && !h.componentsOf(h.rows().back()).exact);            // an empty list counts as no list
    h.add(sample(L"26100.1", L"0xabc/2", 9, 0), {listed(L"comp_three")});    // same image and build: replaced
    rows = h.rows();
    CHECK(rows.size() == 24 && rows.back().added == 9 && rows.back().build == L"26100.1");
    CHECK(h.componentsOf(rows.back()).names == std::vector<std::wstring>{listed(L"comp_three")});
    h.keepOnly([](const Row& x) { return x.id == L"0xdef/1"; });
    CHECK(h.rows().size() == 1);
    CHECK(!fs::exists(root + L"\\builds\\0xabc_2.txt") && fs::exists(root + L"\\builds\\0xdef_1.txt"));
}

TEST(history_gb) {                                       // [math]::Round(bytes / 1GB, 2), dot, no padding
    CHECK(gbText(10ull * 1073741824 + 655000000) == L"10.61");
    CHECK(gbText(5ull * 1073741824 + 214748365) == L"5.2");
    CHECK(gbText(0) == L"0" && gbText(1000) == L"0" && gbText(1073741824) == L"1");
}

TEST(history_missing) {
    auto root = freshDir(L"history_missing");
    fs::create_directories(root + L"\\WinSxS\\" + kComponent);
    History h(root);
    CHECK(h.rows().empty());
    CHECK(!h.isLoaded(L"anything"));
    CHECK_NOTHROW(h.keepOnly([](const Row&) { return true; }));
    h.add(sample(L"1", L"a", 1, 0), {});                 // creates builds.csv and the builds folder
    CHECK(h.rows().size() == 1);
    // A WinSxS without a folder in it is an empty source: nothing counts as loaded
    auto empty = freshDir(L"history_empty");
    fs::create_directories(empty + L"\\WinSxS");
    fs::copy_file(root + L"\\builds.csv", empty + L"\\builds.csv");
    CHECK(!History(empty).isLoaded(L"a"));
}

TEST(history_bad_file) {
    auto root = rootWithFixture(L"history_bad");
    putFile(root + L"\\builds.csv", "\"Build\",\"Edition\"\r\n\"1\",\"x\"\r\n");
    try { History(root).rows(); CHECK(!"threw"); } catch (const Error& e) { CHECK(std::string(e.what()).find("builds.csv") != std::string::npos); }
    const char* head = "\"Build\",\"Edition\",\"Loaded\",\"FilesAdded\",\"FilesReplaced\",\"FilesSkipped\",\"GB\",\"Source\",\"ImageId\"\n";
    putFile(root + L"\\builds.csv", std::string(head) + "\"1\",\"x\",\"t\",\"12x\",\"0\",\"\",\"0\",\"s\",\"i\"\n");
    try { History(root).rows(); CHECK(!"threw"); } catch (const Error& e) { CHECK(std::string(e.what()).find("builds.csv") != std::string::npos); }
    putFile(root + L"\\builds.csv", std::string("\xEF\xBB\xBF") + head + "\"1\",\"x\",\"t\",\"3\",\"0\",\"\",\"0\",\"s\",\"i\"\n\n");   // BOM, LF, blank line
    CHECK(History(root).rows().size() == 1);
}

TEST(history_locked) {
    auto root = rootWithFixture(L"history_locked");
    History h(root);
    auto before = readFile(root + L"\\builds.csv");
    HANDLE held = CreateFileW((root + L"\\builds.csv").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    try { h.add(sample(L"1", L"a", 1, 0), {}); CHECK(!"threw"); }
    catch (const Error& e) { CHECK(std::string(e.what()).find("builds.csv") != std::string::npos); }
    CloseHandle(held);
    CHECK(readFile(root + L"\\builds.csv") == before);
    CHECK(h.rows().size() == 22);
    CHECK(!fs::exists(root + L"\\builds.csv.tmp"));
}


// Held the way Excel does: others may read, nobody may replace or delete
TEST(history_held_by_excel) {
    auto root = rootWithFixture(L"history_excel");
    History h(root);
    h.add(sample(L"1", L"0xabc/2", 1, 0), {listed(L"old_one")});
    auto csv = root + L"\\builds.csv", list = root + L"\\builds\\0xabc_2.txt";
    auto csvBefore = readFile(csv);
    History::retryFor = std::chrono::milliseconds(300);
    HANDLE held = CreateFileW(csv.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    auto t0 = std::chrono::steady_clock::now();
    try { h.add(sample(L"1", L"0xabc/2", 5, 0), {listed(L"new_one")}); CHECK(!"threw"); }
    catch (const Error& e) {
        std::string m = e.what();
        CHECK(m.find("builds.csv") != m.npos && m.find("another program") != m.npos);
    }
    CHECK(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(300));   // it did retry
    CloseHandle(held);
    CHECK(readFile(csv) == csvBefore);
    CHECK(h.componentsOf(h.rows().back()).names == std::vector<std::wstring>{listed(L"new_one")});            // already true: its files are in
    for (auto f : {L"\\builds.csv.tmp", L"\\builds\\0xabc_2.txt.tmp"}) CHECK(!fs::exists(root + f));
    History::retryFor = std::chrono::milliseconds(10000);
    h.add(sample(L"1", L"0xabc/2", 5, 0), {listed(L"new_one")});                                // works once Excel lets go
    CHECK(h.rows().back().added == 5 && h.componentsOf(h.rows().back()).names == std::vector<std::wstring>{listed(L"new_one")});
}

TEST(history_cannot_tell) {                                // an error that is not "not found" is not "no file"
    auto root = rootWithFixture(L"history_cannot_tell");
    CHECK_THROWS(History(root + L"\\|bad").rows());
    CHECK_THROWS(History(root + L"\\|bad").add(sample(L"1", L"a", 1, 0), {}));
}

TEST(history_empty_list) {
    auto root = rootWithFixture(L"history_empty_list");
    History h(root);
    h.add(sample(L"1", L"a", 1, 0), {L"x"});
    putFile(root + L"\\builds\\a.txt", "");
    CHECK(h.componentsOf(h.rows().back()).names.empty() && !h.componentsOf(h.rows().back()).exact);
}

// Modify rights without the right to change permissions, as on a share with Change permission
static bool icacls(const std::wstring& args) {
    std::wstring cmd = L"icacls.exe " + args;
    STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{};
    si.dwFlags = STARTF_USESHOWWINDOW;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code == 0;
}

TEST(history_modify_without_write_dac) {
    auto root = rootWithFixture(L"history_acl");
    History h(root);
    auto csv = root + L"\\builds.csv";
    wchar_t user[256] = L"", domain[256] = L"";
    GetEnvironmentVariableW(L"USERNAME", user, 256); GetEnvironmentVariableW(L"USERDOMAIN", domain, 256);
    // OWNER RIGHTS (S-1-3-4) limited to reading the ACL takes away the owner's implicit WRITE_DAC, for what is made in the folder too
    std::wstring who = std::wstring(L"\"") + domain + L"\\" + user + L"\"";
    for (auto [path, inherit] : {std::pair{csv, L""}, {root, L"(OI)(CI)"}})   // icacls gives a file nothing at all with these
        CHECK(icacls(L"\"" + path + L"\" /inheritance:r /grant:r " + who + L":" + inherit + L"(M) /grant \"*S-1-3-4:" + inherit + L"(RC)\""));
    h.add(sample(L"1", L"a", 1, 0), {L"x"});
    CHECK(h.rows().size() == 23);
    std::error_code ec;
    fs::remove_all(root, ec);                              // files and folder go with their ACLs; Modify includes delete
    CHECK(!ec && !fs::exists(root));
}

TEST(history_list_checked) {
    auto root = freshDir(L"history_list_checked");
    History h(root);
    size_t flushed = 0;
    {
        Fault f([&](const std::wstring& n) { if (n == L"flushed") flushed++; });
        h.add(sample(L"1", L"a", 1, 0), {listed(L"one"), listed(L"two"), listed(L"three")});
    }
    CHECK(flushed == 2);                                  // the list and builds.csv
    auto file = root + L"\\builds\\a.txt";
    auto row = h.rows().back();
    auto bytes = readFile(file);
    const std::string good(bytes.begin(), bytes.end());
    auto line = utf8(listed(L"one")).size() + 1;
    CHECK(h.componentsOf(row).exact && h.componentsOf(row).names.size() == 3);
    CHECK(good.size() > 65 && good.ends_with(sha256({bytes.data(), bytes.size() - std::min<size_t>(65, bytes.size())}) + "\n"));
    auto after = [&](const std::string& text) { putFile(file, text); return h.componentsOf(row); };
    auto changed = good;
    changed[line + 7] = 'x';
    struct { std::string text; size_t readable; } damaged[] = {
        {std::string(good.size(), '\0'), 0}, {good.substr(0, line + 20), 1}, {good.substr(0, 2 * line), 2}, {changed, 3}, {good.substr(0, good.size() - 65), 3},
        {good + good, 6}, {good.substr(line), 2}, {good + utf8(listed(L"four")) + "\n", 4}, {std::string(1 << 20, '_') + "\n" + good, 3}};
    for (auto& d : damaged) {
        auto list = after(d.text);
        CHECK(!list.exact && list.names.size() == d.readable);
    }
    CHECK(after(good).exact);
    h.add(sample(L"2", L"b", 1, 0), {listed(L"one"), L"no component"});
    CHECK(!h.componentsOf(h.rows().back()).exact && h.componentsOf(h.rows().back()).names.size() == 1);
}

// A clean-up trusts a list that is whole: an old one beside a new row would let it remove what the new load brought, and nothing would load it again
TEST(history_list_held) {
    auto root = rootWithFixture(L"history_list_held");
    History h(root);
    h.add(sample(L"1", L"0xabc/2", 1, 3), {listed(L"old_one")});
    auto list = root + L"\\builds\\0xabc_2.txt";
    History::retryFor = std::chrono::milliseconds(300);
    HANDLE held = CreateFileW(list.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(has(message([&] { h.add(sample(L"1", L"0xabc/2", 5, 0), {listed(L"new_one")}); }), "0xabc_2.txt"));
    CloseHandle(held);
    History::retryFor = std::chrono::milliseconds(10000);
    CHECK(h.rows().size() == 23 && h.rows().back().added == 1 && h.rows().back().skipped == 3);                // the old row with the old list
    CHECK(h.componentsOf(h.rows().back()).names == std::vector<std::wstring>{listed(L"old_one")});
    CHECK(!fs::exists(list + L".tmp"));
}

TEST(history_same_image_two_builds) {                     // an image updated in place keeps its ID: both builds share one list, and a clean-up trusts it for each
    History h(rootWithFixture(L"history_two_builds"));
    const std::vector<std::wstring> a{listed(L"both"), listed(L"only_a")}, b{listed(L"both"), listed(L"only_b")};
    h.add(sample(L"26200.1", L"0xabc/1", 1, 0), a);
    h.add(sample(L"26200.2", L"0xabc/1", 1, 0), b);
    auto list = h.componentsOf(h.rows().back());
    CHECK(list.exact && list.names == (std::vector<std::wstring>{listed(L"both"), listed(L"only_b"), listed(L"only_a")}));
    h.add(sample(L"26200.1", L"0xnolist/1", 1, 0), {});   // as loaded by the script: what it had is not known
    h.add(sample(L"26200.2", L"0xnolist/1", 1, 0), b);
    list = h.componentsOf(h.rows().back());
    CHECK(!list.exact && list.names == b);
}
