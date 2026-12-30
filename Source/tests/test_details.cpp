#include "image_fakes.h"
#include "details.h"
#include "images.h"
#include <algorithm>
#include <climits>
using namespace forge;
namespace fs = std::filesystem;

namespace {

const std::wstring kHive = L"\\Windows\\System32\\config\\SOFTWARE", kMums = L"\\Windows\\servicing\\Packages\\";
struct FakePackage { std::wstring identity; DWORD state; std::vector<std::pair<std::wstring, DWORD>> features; std::wstring location = L""; };

template<class F> F offreg(const char* name) { return (F)(void*)GetProcAddress(LoadLibraryExW(L"offreg.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), name); }

// A SOFTWARE hive as an image has it
std::wstring makeHive(const std::wstring& file, const std::vector<FakePackage>& packages, const std::map<std::wstring, std::wstring>& version = {}) {
    auto good = [](DWORD error) { if (error) throw std::runtime_error("offreg: " + std::to_string(error)); };
    auto createKey = offreg<DWORD(WINAPI*)(void*, PCWSTR, PWSTR, DWORD, void*, void**, DWORD*)>("ORCreateKey");
    auto setValue = offreg<DWORD(WINAPI*)(void*, PCWSTR, DWORD, const BYTE*, DWORD)>("ORSetValue");
    auto closeKey = offreg<DWORD(WINAPI*)(void*)>("ORCloseKey");
    void* hive;
    good(offreg<DWORD(WINAPI*)(void**)>("ORCreateHive")(&hive));
    auto make = [&](void* in, const std::wstring& path) {
        void* key = nullptr;
        for (size_t at = 0; at != path.npos;) {           // one level after the other
            size_t end = path.find(L'\\', at);
            void* next;
            good(createKey(key ? key : in, path.substr(at, end == path.npos ? end : end - at).c_str(), nullptr, 0, nullptr, &next, nullptr));
            if (key) closeKey(key);
            key = next;
            at = end == path.npos ? end : end + 1;
        }
        return key;
    };
    void* all = make(hive, L"Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\Packages");
    for (auto& p : packages) {
        void* key = make(all, p.identity);
        good(setValue(key, L"CurrentState", REG_DWORD, (const BYTE*)&p.state, 4));
        if (!p.location.empty()) good(setValue(key, L"InstallLocation", REG_SZ, (const BYTE*)p.location.c_str(), (DWORD)(p.location.size() + 1) * 2));
        if (!p.features.empty()) {
            void* updates = make(key, L"Updates");
            for (auto& [name, state] : p.features) good(setValue(updates, name.c_str(), REG_DWORD, (const BYTE*)&state, 4));
            closeKey(updates);
        }
        closeKey(key);
    }
    closeKey(all);
    void* current = make(hive, L"Microsoft\\Windows NT\\CurrentVersion");
    for (auto& [name, text] : version) good(setValue(current, name.c_str(), REG_SZ, (const BYTE*)text.c_str(), (DWORD)(text.size() + 1) * 2));
    closeKey(current);
    fs::remove(file);
    good(offreg<DWORD(WINAPI*)(void*, PCWSTR, DWORD, DWORD)>("ORSaveHive")(hive, file.c_str(), 10, 0));
    offreg<DWORD(WINAPI*)(void*)>("ORCloseHive")(hive);
    return file;
}

std::wstring id(const wchar_t* name, const wchar_t* version, const wchar_t* language = L"") { return std::wstring(name) + L"~31bf3856ad364e35~amd64~" + language + L"~" + version; }
bool leftovers() {
    for (auto& e : fs::directory_iterator(fs::temp_directory_path())) if (e.path().filename().wstring().starts_with(L"WinSxSForge_" + std::to_wstring(GetCurrentProcessId()))) return true;
    return false;
}

}

TEST(details_version_of_windows) {
    auto dir = freshDir(L"details_version");
    Progress p;
    auto read = [&](const wchar_t* name, const wchar_t* build, const std::map<std::wstring, std::wstring>& version) {
        auto in = dir + L"\\" + name;
        putFile(in + L"\\x", "x");
        auto wim = makeWim(in, build, L"100", {{L"a\\a.dll", "a"}}, {{kHive, makeHive(in + L"\\SOFTWARE", {}, version)}});
        Wim open(wim, p);
        CHECK(versionIn(open, 1, p) == readDetails(open, 1, p).version);
        CHECK(readImageFile(wim, p).editions.at(0).version == (std::wstring(build) == L"26200" ? L"" : versionIn(open, 1, p)));       // only where the build does not tell it
        return versionIn(open, 1, p);
    };
    CHECK(read(L"23", L"22621", {{L"DisplayVersion", L"23H2"}, {L"ReleaseId", L"2009"}}) == L"23H2");
    CHECK(read(L"10", L"19041", {{L"ReleaseId", L"2004"}}) == L"2004");
    CHECK(read(L"25", L"26200", {{L"DisplayVersion", L"25H2"}}) == L"25H2");
    CHECK(read(L"none", L"22621", {}).empty() && read(L"evil", L"22621", {{L"DisplayVersion", L"..\\x"}}).empty());       // it becomes a part of names
    Wim bare(makeWim(dir + L"\\bare", L"22621", L"100", {{L"a\\a.dll", "a"}}), p);
    CHECK(versionIn(bare, 1, p).empty() && !leftovers());
}

TEST(details_of_an_image) {
    auto dir = freshDir(L"details");
    auto fix = id(L"Package_for_RollupFix", L"26100.10248.1.23");
    auto hive = makeHive(dir + L"\\SOFTWARE", {
        {fix, 112, {}}, {id(L"Package_for_RollupFix", L"26100.1742.1.10"), 80, {}}, {id(L"Package_for_RollupFix", L"26100.10251.1.1"), 64, {}, L"\\\\?\\C:\\KB1234567\\1C23E3D9\\metadata\\Windows11.0-KB5143579-x64\\"},
        {id(L"Package_for_KB5121794", L"26100.9544.1.2"), 112, {}},
        {id(L"Microsoft-Windows-Client-LanguagePack-Package", L"10.0.26100.1", L"de-DE"), 112, {}},
        {id(L"Microsoft-Windows-Foundation-Package", L"10.0.26100.1"), 112, {{L"TelnetClient", 255}, {L"TFTP", 64}, {L"SMB1Protocol", 112}}},
        {id(L"Microsoft-Windows-Foundation-Package", L"10.0.26100.10248"), 64, {{L"TFTP", 112}}}});
    putFile(dir + L"\\fix.mum", "<?xml version=\"1.0\"?><assembly description=\"Fix\" supportInformation=\"https://support.microsoft.com/help/5143000\" creationTimeStamp=\"2026-12-05T01:02:03Z\">"
        "<assemblyIdentity name=\"Package_for_RollupFix\" version=\"26100.10248.1.23\" processorArchitecture=\"amd64\" language=\"neutral\" /><package identifier=\"KB5143000\" releaseType=\"Security Update\"></package></assembly>");
    auto wim = makeWim(dir, L"26200", L"10248", {{L"a\\a.dll", "a"}}, {{kHive, hive}, {kMums + fix + L".mum", dir + L"\\fix.mum"}});
    Progress p;
    Wim open(wim, p);
    auto d = readDetails(open, 1, p);
    CHECK(d.readable && d.updates.size() == 4 && !leftovers());
    auto update = [&](const wchar_t* version) { auto it = std::ranges::find(d.updates, version, &Installed::version); return it == d.updates.end() ? Installed{} : *it; };
    auto now = update(L"26100.10248.1.23");
    CHECK(now.name == L"Package_for_RollupFix" && now.state == PackageState::Installed && now.kb == L"KB5143000" && now.title == L"2026-12 Windows 11 Security Update");
    CHECK(update(L"26100.1742.1.10").state == PackageState::Superseded && update(L"26100.10251.1.1").state == PackageState::Staged);
    CHECK(update(L"26100.9544.1.2").kb == L"KB5121794");  // no .mum in the image: from the name, or from where it was installed from
    CHECK(update(L"26100.10251.1.1").kb == L"KB5143579" && update(L"26100.10251.1.1").title == L"Windows 11 Cumulative Update");
    CHECK(update(L"26100.1742.1.10").kb.empty());
    CHECK(d.languages.size() == 1 && d.languages[0].name == L"de-DE" && d.languages[0].title == L"German (Germany)" && d.languages[0].state == PackageState::Installed);
    auto feature = [&](const wchar_t* name) { auto it = std::ranges::find(d.features, name, &Feature::name); return it == d.features.end() ? std::wstring(L"none") : it->state; };
    CHECK(d.features.size() == 3 && feature(L"TelnetClient") == L"As Windows has it" && feature(L"TFTP") == L"Disabled" && feature(L"SMB1Protocol") == L"Enabled");
    CHECK(hasUpdate(d, {.version = L"26100.10248.1.23", .package = L"Package_for_RollupFix"}, 26100));
    p.cancel = true;
    CHECK_THROWS_AS(readDetails(open, 1, p), Cancelled);
    CHECK(!leftovers());
}

TEST(details_that_cannot_be_read) {
    auto dir = freshDir(L"details_bad");
    Progress p;
    auto unreadable = [&](const std::wstring& wim) { Wim open(wim, p); auto d = readDetails(open, 1, p); return !d.readable && d.updates.empty() && d.features.empty() && !leftovers(); };
    CHECK(unreadable(makeWim(dir + L"\\none", L"26200", L"100", {{L"a\\a.dll", "a"}})));
    putFile(dir + L"\\bad", std::string(5000, 'x'));
    CHECK(unreadable(makeWim(dir + L"\\damaged", L"26200", L"100", {{L"a\\a.dll", "a"}}, {{kHive, dir + L"\\bad"}})));
    auto hive = makeHive(dir + L"\\SOFTWARE", {{id(L"Package_for_RollupFix", L"26100.1.1.1"), 112, {}}});
    auto data = readFile(hive);
    data.resize(data.size() / 2);                         // cut off
    writeFile(dir + L"\\cut", data);
    CHECK(unreadable(makeWim(dir + L"\\cutoff", L"26200", L"100", {{L"a\\a.dll", "a"}}, {{kHive, dir + L"\\cut"}})));
}

TEST(details_has_update) {
    ImageDetails d;
    d.updates = {{L"Package_for_RollupFix", L"", L"", L"26100.10248.1.23", PackageState::Installed}, {L"Package_for_RollupFix", L"", L"", L"26100.1742.1.10", PackageState::Superseded},
                 {L"Package_for_RollupFix", L"", L"", L"26100.10300.1.1", PackageState::Staged}, {L"Package_for_DotNetRollup_481", L"", L"", L"10.0.9366.1", PackageState::Installed}};
    auto has = [&](const wchar_t* package, const wchar_t* version, uint32_t ubr = 0) { UpdateInfo u; u.package = package; u.version = version; u.ubr = ubr; return hasUpdate(d, u, 26100); };
    CHECK(has(L"package_for_rollupfix", L"26100.10248.1.23", 10248) && !has(L"Package_for_RollupFix", L"26100.9974.1.99", 9974));      // an older one has files for PCs on its build
    CHECK(!has(L"Package_for_RollupFix", L"26100.10251.1.1", 10251) && !has(L"Package_for_RollupFix", L"26100.10300.1.1", 10300) && !has(L"Package_for_RollupFix", L"26100.10248.1.24", 10248));
    CHECK(!has(L"Package_for_RollupFix", L"26100.1742.1.10", 1742));             // the checkpoint
    CHECK(has(L"Package_for_DotNetRollup_481", L"10.0.9366.1") && !has(L"Package_for_DotNetRollup_481", L"10.0.937.9") && !has(L"Package_for_DotNetRollup_481", L"10.0.10011.1"));
    CHECK(!has(L"Package_for_Other", L"1.0.0.0") && !hasUpdate({}, {}, 26100));
    d.updates[0].name = L"Package_for_DotNetRollup_481", d.updates[0].kb = L"KB5137282", d.updates[0].version = L"10.0.9366.2", d.updates[0].state = PackageState::Installed;          // the one of 26H2 can have the same version, and has other files
    auto net = [&](const wchar_t* kb) { return hasUpdate(d, {.kb = kb, .version = L"10.0.9366.2", .package = L"Package_for_DotNetRollup_481"}, 26100); };
    CHECK(net(L"KB5137282") && net(L"") && !net(L"KB5137299"));
}

TEST(details_load_order) {                                // each builds on those before it
    auto update = [](const wchar_t* kb, const wchar_t* package, const wchar_t* version, uint32_t ubr = 0, bool net = false) { UpdateInfo u; u.kb = kb, u.package = package, u.version = version, u.ubr = ubr, u.dotnet = net; return u; };
    const auto stack = loadKey(update(L"KB1", L"Package_for_ServicingStack_1704", L"19041.1704.1.6"), INT_MAX), before = loadKey(update(L"KB9", L"Package_for_RollupFix", L"19041.1645.1.11", 1645), INT_MAX), month = loadKey(update(L"KB2", L"Package_for_RollupFix", L"19041.1706.1.7", 1706), INT_MAX);
    const auto same = loadKey(update(L"KB0", L"Package_for_RollupFix", L"19041.1704.1.1", 1704), INT_MAX), enable = loadKey(update(L"KB3", L"Package_for_KB5054156", L"26100.1.1.1"), INT_MAX), net = loadKey(update(L"KB4", L"Package_for_DotNetRollup_481", L"10.0.9366.1", 0, true), INT_MAX);
    const auto netfx3 = loadKey(update(L"", L"Microsoft-Windows-NetFx3-OnDemand-Package", L"10.0.26100.1"), INT_MAX);
    CHECK(netfx3 < before && before < stack && stack < same && stack < month && month < enable && enable < net && net < loadKey({}, INT_MAX));
}
