#include "fakes.h"
#include "wimlist.h"
using namespace forge;
namespace {
const std::wstring kMade = L"Image: a. Edition: x.iso. Edition: Windows 11 26H2 Pro. Build: 26300.10248. Updates: KB5043080, KB5143899. Files left out: 12. Made by WinSxSForge 0.06.";
size_t at(const std::string& text, const char* part) { return text.find(part); }
}
TEST(wimlist_from_the_description) {
    auto l = listFrom(kMade);
    CHECK(l && l->image == L"a. Edition: x.iso" && l->edition == L"Windows 11 26H2 Pro" && l->build == L"26300.10248" && l->program == L"WinSxSForge 0.06" && l->later);
    CHECK(l && l->updates == (std::vector<std::wstring>{L"KB5043080", L"KB5143899"}) && l->left.size() == 1 && l->left[0].starts_with(L"12 files"));
    l = listFrom(L"Image: a.iso. Edition: Windows 10 22H2 Pro. Build: 19045.1. Updates: none. Made by WinSxSForge 0.06.");
    CHECK(l && l->updates.empty() && l->left.empty() && l->build == L"19045.1");
    for (auto bad : {L"", L"Builds: 26200.9974, 26100.10253. x", L"Image: a", L"Image: a. Build: 1.1. Edition: b. Updates: none. Made by c."}) CHECK(!listFrom(bad));
}
TEST(wimlist_text_and_file) {
    auto dir = freshDir(L"wimlist");
    CHECK(listPath(L"D:\\a.b\\x (2).wim") == L"D:\\a.b\\x (2).txt" && listPath(L"D:\\a.b\\x.WIM") == L"D:\\a.b\\x.txt");
    auto l = listFrom(kMade).value_or(WimList{});
    l.id = L"0xab", l.made = L"2026-12-22 12:24", l.sha256 = L"0123456789ABCDEF";
    const auto text = listText(l, L"D:\\secret\\x.wim");
    const auto file = listPath(dir + L"\\x.wim");
    for (auto part : {"x.wim", "0xab", "SHA-256:  0123456789ABCDEF", "Windows 11 26H2 Pro", "26300.10248", "2026-12-22 12:24", "WinSxSForge 0.06", "KB5043080", "12 files", "\r\n"}) CHECK(has(text, part));
    CHECK(at(text, "secret") == text.npos && at(text, "KB5043080") < at(text, "KB5143899"));
    CHECK(groupLeftOut({}).empty());
    const auto grouped = groupLeftOut({
        L"amd64_microsoft-windows-iis-corewebengine_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef",
        L"amd64_microsoft-windows-iis-metabase_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef",
        L"amd64_microsoft-windows-netfx35cdfcomp_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef",
        L"amd64_dual_prnms001.inf_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef",
        L"amd64_microsoft-windows-onesettings-client_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef",
        L"amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef"});
    CHECK(has(utf8(grouped), "1 Core OS") && has(utf8(grouped), "2 IIS") && has(utf8(grouped), "1 .NET") && has(utf8(grouped), "1 Drivers") && has(utf8(grouped), "1 Other"));
    const auto noCore = groupLeftOut({L"amd64_microsoft-windows-iis-corewebengine_31bf3856ad364e35_10.0.26100.1_none_0123456789abcdef"});
    CHECK(has(utf8(noCore), "0 Core OS") && has(utf8(noCore), "1 IIS"));
    CHECK(!listedWim(file));
    writeList(file, text);
    CHECK(present(file) && readFile(file) == bytes(text) && listedWim(file) == L"0xab" && !present(file + kPart));
    l.id = L"0xcd";
    writeList(file, listText(l, L"x.wim"));               // its own is replaced
    CHECK(listedWim(file) == L"0xcd");
    { HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); CHECK_THROWS(listedWim(file)); CHECK_THROWS((writeList(file, text), 0)); CloseHandle(h); }
    CHECK(listedWim(file) == L"0xcd" && !present(file + kPart));
    putFile(file, "my notes");                            // that of somebody else is not
    CHECK(!listedWim(file) && has(message([&] { writeList(file, text); }), "not written by this program") && readFile(file) == bytes("my notes") && !present(file + kPart));
}
