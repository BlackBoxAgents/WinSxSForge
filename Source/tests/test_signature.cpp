#include "jobs_fakes.h"
#include "package.h"
#include "signature.h"

namespace {

struct Signed { Signed() { allowUnsigned = false; } ~Signed() { allowUnsigned = true; } };        // as in the window program

std::wstring system32(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    return std::wstring(dir, GetSystemDirectoryW(dir, MAX_PATH)) + L"\\" + name;
}
std::string checked(const std::wstring& file) { return message([&] { HeldFile(file).requireMicrosoft(); }); }

}

TEST(signature_of_microsoft) {
    Signed on;
    const auto dir = freshDir(L"signature"), good = dir + L"\\good.dll", bad = dir + L"\\bad.dll";
    fs::copy_file(system32(L"ntdll.dll"), good);          // signed in the file itself, by Microsoft Windows
    CHECK(checked(good) == "(no Error)");
    auto data = readFile(good);
    data[data.size() / 2] ^= 1;
    writeFile(bad, data);
    CHECK(has(checked(bad), "Windows finds no valid signature of Microsoft on this file (0x"));
    putFile(dir + L"\\none.msu", "MSWIM");
    CHECK(has(checked(dir + L"\\none.msu"), "no valid signature") && has(checked(patch()), "no valid signature"));
    CHECK(has(checked(dir + L"\\missing.msu"), "Cannot open"));
}

TEST(signature_file_is_held) {                            // so that nobody puts another one in its place after the check
    const auto file = freshDir(L"signature_held") + L"\\a.cab";
    putFile(file, "x");
    auto open = [&](DWORD access) { HANDLE h = CreateFileW(file.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); return h != INVALID_HANDLE_VALUE; };
    {
        HeldFile held(file);
        CHECK(open(GENERIC_READ) && !open(GENERIC_WRITE) && !open(DELETE) && !MoveFileW(file.c_str(), (file + L"2").c_str()));
    }
    CHECK(open(GENERIC_WRITE));
}

TEST(signature_unsigned_update_is_refused) {
    ::Job j(L"signature_update", {image2000()});
    RepairSource s(j.root, j.p);
    const auto before = s.inventory();
    {
        Signed on;
        CHECK(has(message([&] { addPackage(patch(), s, j.p); }), "no valid signature of Microsoft"));
        CHECK(s.inventory() == before && s.history().rows().size() == 1 && !there(j.root + L"\\_staging"));
        j.p.step = [&](const std::wstring& what, uint64_t, uint64_t) { if (what == L"Checking the signature") allowUnsigned = true, j.p.cancel = true; };
        CHECK_THROWS_AS(addPackage(patch(), s, j.p), Cancelled);
        CHECK(!there(j.root + L"\\_staging"));
        j.p.cancel = false, j.p.step = nullptr;
    }
    bool held = false;                                    // still when it is unpacked
    Fault f([&](const std::wstring& at) { if (at == L"space") held = !DeleteFileW(patch().c_str()); });
    CHECK(message([&] { addPackage(patch(), s, j.p); }) == "(no Error)" && held);
}

TEST(signature_link_turned_after_the_check) {             // a junction above the file: what was checked is loaded, and not what is there now
    ::Job j(L"signature_link", {image2000()});
    const auto dir = freshDir(L"signature_link_files"), good = dir + L"\\good", bad = dir + L"\\bad", link = dir + L"\\link", file = link + L"\\u.cab";
    fs::create_directories(good), fs::create_directories(bad);
    fs::copy_file(patch(), good + L"\\u.cab"), fs::copy_file(twoParts(), bad + L"\\u.cab");
    auto point = [&](const std::wstring& to) { fs::remove(link); return !_wsystem((L"mklink /J \"" + link + L"\" \"" + to + L"\" >nul").c_str()); };
    CHECK(point(good));
    RepairSource s(j.root, j.p);
    bool turned = false, stays = false;
    Fault f([&](const std::wstring& at) { if (at == L"space") turned = point(bad), stays = !MoveFileW(good.c_str(), (good + L"2").c_str()); });
    CHECK(message([&] { addPackage(file, s, j.p); }) == "(no Error)" && turned && stays);
    const auto rows = s.history().rows();
    CHECK(rows.size() == 2 && rows[1].edition == L"KB300" && rows[1].source == file);
    CHECK(there(s.winsxs() + L"\\" + comp(L"net", 300) + L"\\net.dll") && !there(s.winsxs() + L"\\" + comp(L"other", 300)));
}

TEST(signature_real_path) {                               // on each kind of disk the update can be read by it
    const auto file = patch();
    auto real = [](const std::wstring& path) { return HeldFile(path).realPath(); };
    auto reads = [&](const std::wstring& path) { Progress p; return !openPackages(path, freshDir(L"signature_real") + L"\\p", 26100, p).empty() && sha256File(path) == sha256File(patch()); };
    CHECK(NoCaseEqual()(real(file), real(real(file))) && reads(real(file)));
    // As a volume without a drive letter gives it
    HANDLE h = CreateFileW(file.c_str(), 0, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    wchar_t text[1024] = L"";
    CHECK(GetFinalPathNameByHandleW(h, text, 1024, VOLUME_NAME_NT));
    CloseHandle(h);
    CHECK(reads(L"\\\\?\\GLOBALROOT" + std::wstring(text)));
    // A share, if this PC lets us use its own
    const auto share = L"\\\\localhost\\" + file.substr(0, 1) + L"$" + file.substr(2);
    std::error_code ec;
    if (fs::exists(share, ec)) CHECK(real(share).starts_with(L"\\\\?\\UNC\\") && reads(real(share)));
    else printf("  no share to test with\n");
}
