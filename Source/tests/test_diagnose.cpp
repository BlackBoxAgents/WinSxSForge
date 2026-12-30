#include "fakes.h"
#include "diagnose.h"
#include "wim.h"
#include "wimbuild.h"
using namespace forge;

TEST(diagnose_parse_and_check_log) {
    auto dir = freshDir(L"diagnose_log");
    const std::wstring compHit = L"amd64_microsoft-windows-charmap_31bf3856ad364e35_10.0.26100.1742_none_0123456789abcdef";
    const std::wstring compMiss = L"amd64_microsoft-windows-netfx35cdfcomp_31bf3856ad364e35_10.0.26100.4349_none_fedcba9876543210";
    auto src = dir + L"\\src";
    putFile(src + L"\\" + compHit + L"\\charmap.exe", "exe");
    putFile(src + L"\\Manifests\\" + compHit + L".manifest", "<assembly/>");
    Progress p;
    const auto wim = dir + L"\\repair.wim";
    captureWim(wim, src, L"\\Windows\\WinSxS", kRepairImage, L"Image: test.iso. Edition: Windows 11 25H2 Pro. Build: 26200.1742. Updates: none. Made by WinSxSForge 0.08.", p);

    const std::string logText =
        "2026-12-29 10:00:01, Info CSI 00000001 Normal line amd64_microsoft-windows-ignored_31bf3856ad364e35_10.0.26100.1_none_1111111111111111\r\n"
        "2026-12-29 10:00:02, Info CSI 00000002 (F) Cannot repair member file [l:11]'charmap.exe' of " + utf8(compHit) + ", version 10.0.26100.1742\r\n"
        "2026-12-29 10:00:03, Error CBS Failed to find payload for " + utf8(compMiss) + " [HRESULT = 0x800f081f - CBS_E_SOURCE_MISSING]\r\n"
        "2026-12-29 10:00:04, Error DISM Error 0x80070070 not enough space on scratch\r\n";
    const auto logFile = dir + L"\\CBS.log";
    putFile(logFile, logText);

    auto res = checkRepairLog(wim, logFile, p);
    CHECK(res.components.size() == 2);
    CHECK(res.components[0].component == compHit && res.components[0].file == L"charmap.exe" && res.components[0].inWim);
    CHECK(res.components[1].component == compMiss && !res.components[1].inWim && res.components[1].netfx3);
    const auto report = formatLogCheck(res);
    CHECK(has(utf8(report), "1 in this WIM, 1 not"));
    CHECK(has(utf8(report), "0x800f081f") && has(utf8(report), "0x80070070") && has(utf8(report), ".NET Framework 3.5"));

    // UTF-16LE BOM log support
    std::wstring wlog = L"Error 0x800f0915 " + compHit + L"\r\n";
    std::string utf16("\xFF\xFE", 2);
    for (wchar_t c : wlog) utf16.push_back((char)(c & 0xFF)), utf16.push_back((char)((c >> 8) & 0xFF));
    auto p16 = parseRepairLog(utf16);
    CHECK(p16.components.size() == 1 && p16.components[0].component == compHit && !p16.hints.empty());
}
TEST(diagnose_real_log_lines) {
    const std::string a = "amd64_microsoft-windows-wmi-core_31bf3856ad364e35_10.0.26100.1_none_1111111111111111", b = "amd64_microsoft-windows-charmap_31bf3856ad364e35_10.0.26100.1_none_2222222222222222";
    // A log without damage names components too
    auto healthy = parseRepairLog("2026-12-26 11:26:56, Info  CBS  Loaded Servicing Stack with Core: C:\\WINDOWS\\winsxs\\" + a + "\\cbscore.dll\r\n2026-12-26 11:26:57, Info  CBS  Wrote pending.xml\r\n");
    CHECK(healthy.components.empty() && healthy.hints.empty());
    CHECK(has(utf8(formatLogCheck(healthy)), "names no damaged"));
    // The summary of DISM: the file is after the folder, and what was repaired is no problem any more
    auto l = parseRepairLog("(p)\tCSI Payload Corrupt\t(w)\t(n)\t" + a + "\\wbemcore.dll\r\n(p)\tCSI Payload Corrupt\t(w)\t(Fixed)\t" + b + "\\charmap.exe\r\n");
    CHECK(l.components.size() == 1 && l.components[0].component == wide(a) && l.components[0].file == L"wbemcore.dll");
    // sfc does not name the folder
    auto sfc = parseRepairLog("2026-12-29 10:00:02, Info CSI 00000002 [SR] Cannot repair member file [l:11]'charmap.exe' of Microsoft-Windows-Charmap, version 10.0.26100.1742, arch amd64\r\n");
    CHECK(sfc.components.empty() && sfc.hints.size() == 1 && has(utf8(sfc.hints[0]), "sfc"));
}
