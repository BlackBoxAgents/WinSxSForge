#include "fakes.h"
#include "cleanup.h"
#include "details.h"
#include "loader.h"
#include "signature.h"
#include "tasks.h"
#include "wim.h"
#include <wimlib.h>
#include <winioctl.h>
#include <algorithm>
#include <climits>
#include <map>
#include <set>
using namespace forge;
namespace fs = std::filesystem;

static std::wstring comp(const std::wstring& name, const std::wstring& version, const std::wstring& language = L"none") {
    return L"amd64_" + name + L"_31bf3856ad364e35_10.0." + version + L"_" + language + L"_0123456789abcdef";
}
static const std::wstring kNtdll = L"microsoft-windows-ntdll";
static const std::wstring kTemp = fs::temp_directory_path().wstring() + L"WinSxSForge_";
static std::wstring workFolder() { return kTemp + std::to_wstring(GetCurrentProcessId()); }

// Everything in dir as image 1. extra: path in the image -> a file of the disk, for names Windows cannot store
static void packWim(const std::wstring& dir, const std::wstring& file, const std::map<std::wstring, std::wstring>& extra = {}) {
    loadWimlib();
    WIMStruct* wim = nullptr;
    ok(wimlib_create_new_wim(WIMLIB_COMPRESSION_TYPE_NONE, &wim));
    ok(wimlib_add_image(wim, dir.c_str(), L"content", nullptr, WIMLIB_ADD_FLAG_NO_ACLS));
    for (auto& [inside, from] : extra) ok(wimlib_add_tree(wim, 1, from.c_str(), inside.c_str(), WIMLIB_ADD_FLAG_NO_ACLS));
    ok(wimlib_write(wim, file.c_str(), WIMLIB_ALL_IMAGES, 0, 1));
    wimlib_free(wim);
}

static std::string mum(const std::string& name, const std::string& version, const std::string& kb, const std::string& inside = "") {
    return "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"" + name + "\" version=\"" + version + "\" processorArchitecture=\"amd64\" language=\"neutral\" />"
           "<package identifier=\"" + kb + "\" releaseType=\"Update\">" + inside + "</package></assembly>";
}

struct Patch {                                            // a monthly MSU: a WIM with the lists, and a PSF with the pieces
    std::string version = "26100.3000.1.1", kb = "KB3000";
    std::vector<std::pair<std::string, Bytes>> pieces;    // <component>\[n\|f\]<file> -> what is stored
    std::map<std::wstring, std::string> manifests;        // component -> text
    std::map<std::wstring, std::wstring> extra;           // for packWim
    std::function<void(std::string&)> edit;               // spoils the list of pieces
    std::wstring stack;                                   // a servicing stack CAB that goes in as well
    std::string stamp;                                    // attributes of <assembly>

    std::wstring save(const std::wstring& dir) const {
        std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Container><Files>\n<File id=\"1\" name=\"historycix.cab\" length=\"1\" time=\"1\" attr=\"128\">\n</File>\n";
        Bytes psf(64, 0);
        for (auto& [name, data] : pieces) {
            auto hash = "<Hash alg=\"SHA256\" value=\"" + sha256(data) + "\" />\n";
            xml += "<File id=\"2\" name=\"" + name + "\" length=\"9\" time=\"1\" attr=\"128\">\n" + hash + "<Delta>\n<Source type=\"RAW\" offset=\"" +
                   std::to_string(psf.size()) + "\" length=\"" + std::to_string(data.size()) + "\">\n" + hash + "</Source>\n</Delta>\n</File>\n";
            psf.insert(psf.end(), data.begin(), data.end());
        }
        xml += "</Files></Container>";
        if (edit) edit(xml);
        putFile(dir + L"\\inner\\express.psf.cix.xml", xml);
        auto update = mum("Package_for_RollupFix", version, kb);
        putFile(dir + L"\\inner\\update.mum", update.replace(update.find("<assembly>"), 10, "<assembly" + stamp + ">"));
        for (auto& [name, text] : manifests) putFile(dir + L"\\inner\\" + name + L".manifest", text);
        fs::create_directories(dir + L"\\outer");
        writeFile(dir + L"\\outer\\Windows11.0-x64.psf", psf);
        packWim(dir + L"\\inner", dir + L"\\outer\\Windows11.0-x64.wim", extra);
        if (!stack.empty()) fs::copy_file(stack, dir + L"\\outer\\SSU-26100.2999-x64.cab");
        packWim(dir + L"\\outer", dir + L"\\patch.msu");
        return dir + L"\\patch.msu";
    }
};

static const std::string kEmpty = "<assembly />";
// The digest written out
static std::string file(const std::string& name, const std::string& digest) {
    return "<file name=\"" + name + "\"><hash><dsig:DigestValue>" + digest + "</dsig:DigestValue></hash></file>";
}

// A repair source that holds ntdll and app 26100.1
static void fillSource(const std::wstring& root, const std::wstring& family = L"26100") {
    putFile(root + L"\\WinSxS\\" + comp(kNtdll, family + L".1") + L"\\ntdll.dll", "ntdll");
    putFile(root + L"\\WinSxS\\" + comp(L"app", family + L".1") + L"\\app.dll", "the first app");
    putFile(root + L"\\WinSxS\\Manifests\\" + comp(L"app", family + L".1") + L".manifest", kEmpty);
}
static const Bytes kNewApp = withPrefix(makeDelta("the first app", "the second app"));
static Patch small() {
    Patch p;
    p.pieces = {{utf8(comp(L"app", L"26100.3000")) + "\\f\\app.dll", kNewApp}};
    p.manifests = {{comp(L"app", L"26100.3000"), listing("app.dll", "the second app")}};
    return p;
}

static std::string text(const std::wstring& path) { auto b = readFile(path); return {b.begin(), b.end()}; }
// Nothing of a load that failed may stay behind
static bool untouched(RepairSource& s, const FileMap& before) {
    return s.inventory() == before && !fs::exists(s.root() + L"\\_staging") && !fs::exists(workFolder()) && s.history().rows().empty();
}

TEST(load_order) {
    auto dir = freshDir(L"load_order");
    auto msu = [&](const std::wstring& name, const wchar_t* part) {
        putFile(dir + L"\\" + name + L".src\\" + part, "x");
        packWim(dir + L"\\" + name + L".src", dir + L"\\" + name + L".msu");
        return dir + L"\\" + name + L".msu";
    };
    CHECK(loadOrder(msu(L"a", L"SSU-26100.1742-x64.cab")) == 1742);
    CHECK(loadOrder(msu(L"b", L"Windows11.0-KB1-x64.wim")) == INT_MAX);
    CHECK(loadOrder(msu(L"c", L"SSU-26100.99999999999-x64.cab")) == INT_MAX);
    putFile(dir + L"\\damaged.msu", "MSWIM but no more than that"); putFile(dir + L"\\other.CAB", "MSCF"); putFile(dir + L"\\short.msu", "M");
    for (auto name : {L"\\damaged.msu", L"\\other.CAB", L"\\short.msu", L"\\missing.msu"}) CHECK(loadOrder(dir + name) == INT_MAX);
    CHECK(loadOrder(dir + L"\\missing.wim") == 0 && loadOrder(dir + L"\\missing.iso") == 0);
}

TEST(load_order_of_updates) {                             // by the servicing stack, then by the build, then .NET by its version. The window and the loader give the same
    auto dir = freshDir(L"load_order_all"), root = dir + L"\\RS";
    fillSource(root);
    int n = 0;
    auto cab = [&](const char* package, const char* version, const char* kb) { return makeCab(dir + L"\\" + wide(kb), {{"update.mum", mum(package, version, kb)}, {utf8(comp(L"new" + std::to_wstring(++n), L"26100.5000")) + ".manifest", kEmpty}}); };
    auto msu = [&](const char* version, const char* kb, bool stack) {
        Patch p;
        p.version = version, p.kb = kb;
        p.pieces = {{utf8(comp(L"app", L"26100." + std::to_wstring(3000 + ++n))) + "\\n\\app.dll", withPrefix(makeDelta("", "new app"))}};
        p.manifests = {{comp(L"app", L"26100." + std::to_wstring(3000 + n)), listing("app.dll", "new app")}};
        if (stack) p.stack = makeCab(dir + L"\\ssu" + wide(kb), {{"update.mum", mum("Package_for_ServicingStack_2999", "26100.2999.1.1", "KB2999")}, {"x.manifest", "m"}});       // the same number for both
        return p.save(dir + L"\\" + wide(kb));
    };
    // The newest first, and the file dates say the opposite of the versions
    const std::vector<std::wstring> files{cab("Package_for_DotNetRollup_481", "10.0.10000.1", "KB7"), cab("Package_for_DotNetRollup_481", "10.0.9366.1", "KB6"), cab("Package_for_DotNetRollup_481", "10.0.9366.1", "KB5"),
        cab("Package_for_RollupFix", "26100.10000.1.1", "KB4"), cab("Package_for_RollupFix", "26100.9999.1.1", "KB3"), msu("26100.3002.1.1", "KB2", true), msu("26100.3001.1.1", "KB1", true)};
    for (size_t i = 0; i < files.size(); i++) fs::last_write_time(files[i], fs::file_time_type::clock::now() - std::chrono::hours(100 - i));
    const std::wstring wanted = L"KB1 KB2 KB3 KB4 KB5 KB6 KB7 ";
    Progress p;
    std::vector<UpdateRow> list;
    CHECK(addUpdates(list, peekAll(files, 26100, p), nullptr, 26100).added == files.size());
    std::wstring shown, loaded;
    for (auto& r : list) shown += r.info.kb + L" ";
    if (shown != wanted) printf("  the window: %s\n", utf8(shown).c_str());
    CHECK(shown == wanted);
    RepairSource s(root, p);
    CHECK(message([&] { loadFiles(files, s, p); }) == "(no Error)");
    for (auto& r : s.history().rows()) loaded += r.edition + L" ";
    if (loaded != wanted) printf("  the loader: %s\n", utf8(loaded).c_str());
    CHECK(loaded == wanted);
}

TEST(package_load) {
    auto dir = freshDir(L"package_load"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small().save(dir);
    Progress p;
    std::string log;
    p.log = p.warn = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
    RepairSource s(root, p);
    addPackage(patch, s, p);
    auto app = comp(L"app", L"26100.3000");
    CHECK(text(s.winsxs() + L"\\" + app + L"\\app.dll") == "the second app");
    CHECK(text(s.winsxs() + L"\\Manifests\\" + app + L".manifest") == listing("app.dll", "the second app"));
    CHECK(s.inventory().size() == 5 && !fs::exists(root + L"\\_staging") && !fs::exists(workFolder()));
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].build == L"26100.3000" && rows[0].edition == L"KB3000" && rows[0].added == 2 && rows[0].skipped == 0 && rows[0].source == patch);
    CHECK(rows[0].id == wide(sha256File(patch)));
    CHECK(has(log, "1 components needed, 1 not complete here yet, 1 files to rebuild") && has(log, "Done: 2 added, 0 compressed files replaced by whole ones, 0.00 GB"));
    addPackage(patch, s, p);
    CHECK(has(log, "Already loaded, skipped") && s.history().rows().size() == 1);
}

TEST(package_escape) {                                    // Review Focus 2
    auto dir = freshDir(L"package_escape"), root = dir + L"\\RS";
    putFile(dir + L"\\evil.txt", "evil");
    fillSource(root);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    auto app = comp(L"app", L"26100.3000");
    auto refused = [&](const wchar_t* name, const Patch& patch, const char* shown) {
        auto file = patch.save(dir + L"\\" + name);
        auto m = message([&] { addPackage(file, s, p); });
        CHECK(has(m, "path that is not allowed") && has(m, shown));
        CHECK(untouched(s, before));
    };
    for (std::string name : {"\\..\\..\\evil.dll", "\\n\\..\\..\\evil.dll", "\\\\evil.dll", "\\C:\\evil.dll", "\\evil.dll:stream"}) {
        auto patch = small();
        patch.pieces.push_back({utf8(app) + name, bytes("evil")});
        static int n = 0;
        refused((L"piece" + std::to_wstring(++n)).c_str(), patch, "evil.dll");
    }
    auto patch = small();
    patch.pieces.push_back({"..\\evil.dll", bytes("evil")});
    refused(L"component", patch, "..");
    patch = small();
    patch.manifests[app] = "<assembly>" + listed("app.dll", "the second app") + listed("..\\..\\evil.dll", "evil") + "</assembly>";
    refused(L"manifest", patch, "..\\..\\evil.dll");
    patch = small();
    patch.extra = {{L"\\x:" + app + L".manifest", dir + L"\\evil.txt"}};
    refused(L"wim", patch, "x:amd64_app");
    for (auto& e : fs::recursive_directory_iterator(dir)) CHECK(e.path().filename() != L"evil.dll");
}

TEST(package_list_format) {
    auto dir = freshDir(L"package_list_format"), root = dir + L"\\RS";
    fillSource(root);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    const std::pair<const char*, const char*> edits[] = {
        {"offset=\"64\"", "offset=\"99999999999999999999999\""}, {"offset=\"64\"", "offset=\"-1\""}, {"offset=\"64\"", "offset=\"\""},
        {"offset=\"64\" length=\"", "offset=\"64\" length=\"4294967296"}, {"type=\"RAW\"", "type=\"PA31\""}, {"alg=\"SHA256\"", "alg=\"SHA1\""}, {"value=\"", "value=\"0"},
        {"<Delta>", "<Other>"}, {"<File id=\"2\" name=", "<File id=\"2\" title="}, {"</Source>\n</Delta>\n</File>\n</Files></Container>", "</Source></Delta></File><File id=\"3\" name=\"a\\b\""},
        {"</Files>", "<File></File></Files>"}, {"</Files>", "<File/></Files>"}, {"</Files>", "</Files><File"}};
    int n = 0;
    for (auto& [from, to] : edits) {
        auto patch = small();
        patch.edit = [&](std::string& xml) {
            auto at = xml.find(from, xml.find("<File id=\"2\""));
            if (at == xml.npos) throw std::runtime_error(from);
            xml.replace(at, strlen(from), to);
        };
        auto file = patch.save(dir + L"\\" + std::to_wstring(n++));
        CHECK(has(message([&] { addPackage(file, s, p); }), "The list of files in this update has a format this program does not know."));
        CHECK(untouched(s, before));
    }
    auto none = small();
    none.edit = [](std::string& xml) { xml = "<Container><Files>\n</Files></Container>"; };
    auto empty = none.save(dir + L"\\empty");
    CHECK(has(message([&] { addPackage(empty, s, p); }), "The list of files in this update has a format this program does not know."));
    CHECK(untouched(s, before));
    auto twice = small();
    twice.pieces.push_back({utf8(comp(L"app", L"26100.3000")) + "\\n\\APP.dll", withPrefix(makeDelta("", "another app"))});
    auto file = twice.save(dir + L"\\twice");
    CHECK(has(message([&] { addPackage(file, s, p); }), "APP.dll"));               // two pieces for one file
    CHECK(untouched(s, before));
}

TEST(package_without_a_hash) {                            // the manifest has to vouch for each file: else a wrong one would be taken as it is
    auto dir = freshDir(L"package_without_a_hash"), root = dir + L"\\RS";
    fillSource(root);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    const auto app = comp(L"app", L"26100.3000");
    int n = 0;
    for (std::string list : {std::string("<file name=\"app.dll\" />"), std::string("<file name=\"app.dll\"></file>"), file("app.dll", ""), file("app.dll", "qvTGHdzF6KLavt4PO0gs2a6pQ00="), listed("other.dll", "x"), std::string()}) {
        auto patch = small();                             // no digest, an empty one, a SHA-1, another file, none at all
        patch.manifests[app] = "<assembly>" + list + "</assembly>";
        auto msu = patch.save(dir + L"\\" + std::to_wstring(n));
        CHECK(has(message([&] { addPackage(msu, s, p); }), "no SHA-256 for app.dll"));
        auto cab = makeCab(dir + L"\\cab" + std::to_wstring(n++), {{"update.mum", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000")}, {utf8(app) + ".manifest", patch.manifests[app]}, {utf8(app) + "\\app.dll", "the second app"}});
        CHECK(has(message([&] { addPackage(cab, s, p); }), "no SHA-256 for app.dll"));
        CHECK(untouched(s, before));
    }
}

TEST(package_way_back_without_a_hash) {                   // updates of Windows 10 from 2021 have files in r that no manifest names. What is made from them is checked
    const std::string first = "the first app, the first app, the first app", middle = "the middle app, the middle app, the middle app", newest = "the newest app, the newest app";
    const auto older = comp(L"app", L"26100.3000"), app = comp(L"app", L"26100.4000");
    auto cab = [&](const std::wstring& dir, const char* kb, const std::wstring& c, const std::string& list, std::vector<std::pair<std::string, Bytes>> files) {
        std::vector<std::pair<std::string, std::string>> all{{"update.mum", mum("Package_for_DotNetRollup", std::string("10.0.") + (kb + 2) + ".1", kb)}, {utf8(c) + ".manifest", list}};
        for (auto& [name, data] : files) all.push_back({utf8(c) + "\\" + name, std::string(data.begin(), data.end())});
        return makeCab(dir, all);
    };
    for (bool good : {true, false}) {
        auto dir = freshDir(good ? L"package_way_back" : L"package_way_back_bad"), root = dir + L"\\RS";
        fillSource(root);
        fs::remove_all(root + L"\\WinSxS\\" + comp(L"app", L"26100.1"));
        Progress p;
        std::string log;
        p.log = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
        RepairSource s(root, p);
        const auto before = s.inventory();
        const auto back = withPrefix(makeDelta(middle, good ? first : "another app, another app"));
        for (std::string wrong : {"r\\other.dll", "n\\r\\app.dll", "f\\r\\app.dll", "x\\app.dll"}) {                         // of a file that is not listed, stored otherwise, or no way back
            const auto file = cab(dir + L"\\wrong" + std::to_wstring(wrong.size()) + wide(wrong.substr(0, 1)), "KB3000", older, listing("app.dll", middle), {{"app.dll", bytes(middle)}, {wrong, back}});
            CHECK(has(message([&] { addPackage(file, s, p); }), "has no SHA-256 for") && untouched(s, before));
        }
        log.clear();
        addPackage(cab(dir + L"\\1", "KB3000", older, listing("app.dll", middle), {{"app.dll", bytes(middle)}, {"r\\app.dll", back}}), s, p);
        CHECK(has(log, "1 files that lead back") && fs::exists(s.winsxs() + L"\\" + older + L"\\r\\app.dll"));
        log.clear();
        addPackage(cab(dir + L"\\2", "KB4000", app, listing("app.dll", newest), {{"f\\app.dll", withPrefix(makeDelta(first, newest))}}), s, p);
        const auto made = s.winsxs() + L"\\" + app + L"\\app.dll";
        CHECK(log.find("lead back") == log.npos && fs::exists(made) == good && s.history().rows().back().skipped == (good ? 0u : 1u));
        if (good) CHECK(text(made) == newest);
    }
}

TEST(package_cabs) {
    auto dir = freshDir(L"package_cabs"), root = dir + L"\\RS";
    fillSource(root);
    Progress p;
    std::string log;
    p.log = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
    RepairSource s(root, p);
    auto before = s.inventory();
    auto app = utf8(comp(L"app", L"26100.4000"));
    auto content = [](const std::wstring& file) { auto b = readFile(file); return std::string(b.begin(), b.end()); };
    auto cab = makeCab(dir + L"\\0", {{"update.mum", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000")}, {app + ".manifest", listing("sub\\net.dll", "net")}, {app + "\\sub\\net.dll", "net"}});
    for (int i = 1; i < 12; i++) cab = makeCab(dir + L"\\" + std::to_wstring(i), {{"inner.cab", content(cab)}});
    CHECK(has(message([&] { addPackage(cab, s, p); }), "CAB files inside each other"));
    CHECK(untouched(s, before));
    auto real = makeCab(dir + L"\\real", {{"WSUSSCAN.cab", "not looked at"}, {"net.cab", content(dir + L"\\1\\t.cab")}});
    CHECK(message([&] { addPackage(real, s, p); }) == "(no Error)");
    CHECK(text(s.winsxs() + L"\\" + wide(app) + L"\\sub\\net.dll") == "net" && s.history().rows().at(0).build == L"10.0.9999.1");

    auto safe = makeCab(dir + L"\\safe", {{"update.mum", mum("Package_for_SafeOSDU", "26100.5000.1.1", "KB5000")}, {"x.manifest", "m"}});
    CHECK(message([&] { addPackage(safe, s, p); }) == "(no Error)");
    CHECK(has(log, "Holds nothing for a repair source (recovery or setup files), not needed") && s.history().rows().at(1).edition == L"KB5000");
    CHECK(!fs::exists(root + L"\\_staging") && !fs::exists(workFolder()));
    auto express = makeCab(dir + L"\\express", {{"update.mum", mum("Package_for_RollupFix", "26100.5001.1.1", "KB5001")}, {"express.psf.cix.xml", "x"}});
    CHECK(has(message([&] { addPackage(express, s, p); }), "t.cab keeps its files in a separate .psf. Use the MSU instead."));
    putFile(dir + L"\\none.cab", "nothing");
    CHECK(has(message([&] { addPackage(dir + L"\\none.cab", s, p); }), "Not an MSU or CAB file, or it is damaged."));
}

// The monthly updates of Windows 10: a CAB with toc.xml around the servicing stack and the update, whose files are in several CABs
TEST(package_of_windows_10) {
    auto dir = freshDir(L"package_windows10");
    Progress p;
    auto content = [](const std::wstring& file) { auto b = readFile(file); return std::string(b.begin(), b.end()); };
    auto string = [](const Bytes& b) { return std::string(b.begin(), b.end()); };
    auto app = utf8(comp(L"app", L"26100.4000")), other = utf8(comp(L"app", L"26100.4001"));
    auto one = makeCab(dir + L"\\1", {{app + ".manifest", listing("app.dll", "new app")}, {app + "\\n\\app.dll", string(withPrefix(makeDelta("", "new app")))}, {"Some-Package~31bf~amd64~~10.0.1.1.mum", "x"}, {"update.cat", "signed too"}, {"a~31bf3856ad364e35~amd64~de-DE~10.0.1.1.cat", "german"}});
    auto two = makeCab(dir + L"\\2", {{other + ".manifest", listing("app.dll", "other app")}, {other + "\\app.dll", "other app"}, {"a~31bf3856ad364e35~amd64~~10.0.1.1.cat", "signed"}});
    auto update = mum("Package_for_RollupFix", "26100.4000.1.1", "KB4000");
    auto pack = [&](const wchar_t* name, const std::string& list, bool both) {
        std::vector<std::pair<std::string, std::string>> files{{"update.mum", update}, {"cabinet.cablist.ini", list}, {"Cab_1_for_KB4000.cab", content(one)}};
        if (both) files.push_back({"Cab_2_for_KB4000.cab", content(two)});
        files.push_back({"update.cat", "of the update itself"});
        auto inner = makeCab(dir + L"\\" + name + L"_i", files);
        auto stack = makeCab(dir + L"\\" + name + L"_s", {{"update.mum", mum("Package_for_ServicingStack_3999", "26100.3999.1.1", "KB3999")}, {utf8(comp(L"stack", L"26100.3999")) + ".manifest", kEmpty}});
        auto outer = makeCab(dir + L"\\" + name + L"_o", {{"update.mum", update}, {"toc.xml", "<TOC />"}, {"Windows10.0-KB4000-x64.cab", content(inner)}, {"SSU-26100.3999-x64.cab", content(stack)}});
        return makeCab(dir + L"\\" + name + L"_msu", {{"WSUSSCAN.cab", "not looked at"}, {"Windows10.0-KB4000-x64.cab", content(outer)}});
    };
    const std::string both = "[CabName]\r\nCabinet1 = Cab_1_for_KB4000.cab\r\nCabinet2 = Cab_2_for_KB4000.cab\r\n";
    auto root = dir + L"\\RS";
    fillSource(root);
    RepairSource s(root, p);
    auto before = s.inventory();
    auto half = pack(L"half", both, false);               // a CAB that is on its list and not there
    CHECK(has(message([&] { addPackage(half, s, p); }), "format this program does not know") && untouched(s, before));
    auto good = pack(L"good", both, true);
    CHECK(peekUpdate(good, 26100, p).kb == L"KB4000" && peekUpdate(good, 26100, p).ubr == 4000);
    CHECK(message([&] { addPackage(good, s, p); }) == "(no Error)");
    CHECK(text(s.winsxs() + L"\\" + wide(app) + L"\\app.dll") == "new app" && text(s.winsxs() + L"\\" + wide(other) + L"\\app.dll") == "other app");
    CHECK(s.history().rows().at(0).edition == L"KB4000" && s.history().rows().at(0).build == L"26100.4000" && fs::exists(s.winsxs() + L"\\Manifests\\" + comp(L"stack", L"26100.3999") + L".manifest"));
    CHECK(namesIn(s.winsxs() + L"\\Catalogs").size() == 2);
    CHECK(!fs::exists(workFolder()));
    // A list of contents, and no CAB in it: its files count
    const auto third = utf8(comp(L"app", L"26100.4002"));
    const auto plain = makeCab(dir + L"\\plain", {{"update.mum", mum("Package_for_RollupFix", "26100.4002.1.1", "KB4002")}, {"toc.xml", "<TOC />"}, {third + ".manifest", listing("app.dll", "third app")}, {third + "\\app.dll", "third app"}});
    CHECK(message([&] { addPackage(plain, s, p); }) == "(no Error)" && fs::exists(s.winsxs() + L"\\" + wide(third) + L"\\app.dll"));
}

// As Microsoft makes them: files under numbers, some as a delta on another file of the same CAB, and an index with the names
TEST(package_numbered_cab) {
    auto dir = freshDir(L"package_numbered"), root = dir + L"\\RS";
    fillSource(root);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    auto app = utf8(comp(L"app", L"26100.4000")), other = utf8(comp(L"app", L"26100.4001"));
    auto string = [](const Bytes& b) { return std::string(b.begin(), b.end()); };
    auto hash = [](const std::string& content) { return "<Hash alg=\"SHA256\" value=\"" + sha256(bytes(content)) + "\"/>"; };
    const auto deltaA = string(makeDelta("", "file a"));                       // once: a delta holds the time
    int made = 0;
    auto buildWith = [&](const std::function<void(std::string&)>& edit, bool extra = false) {
        struct { std::string name, stored, type, basis, whole, data; } files[] = {
            {"update.mum", "update.mum", "RAW", "", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000"), ""},
            {app + ".manifest", app + ".manifest", "RAW", "", "<assembly>" + listed("a.dll", "file a") + listed("sub\\b.dll", "file b") + "</assembly>", ""},
            {app + "\\a.dll", "0", "PA30", "", "file a", deltaA},
            {app + "\\sub\\b.dll", "1", "PA30", "<Basis file=\"3\"/>", "file b", string(makeDelta("file a", "file b"))},
            {other + ".manifest", other + ".manifest", "RAW", "", kEmpty, ""}};
        std::vector<std::pair<std::string, std::string>> inside;
        std::string xml = "<?xml version=\"1.0\"?><Container type=\"CAB\"><Description/><Files>";
        int id = 0;
        for (auto& f : files) {
            if (f.type == "RAW") f.data = f.whole;
            inside.emplace_back(f.stored, f.data);
            xml += "<File id=\"" + std::to_string(++id) + "\" name=\"" + f.name + "\" length=\"1\">" + hash(f.whole) + "<Delta><Source type=\"" + f.type + "\" name=\"" + f.stored + "\">" +
                   hash(f.data) + "</Source>" + f.basis + "</Delta></File>";
        }
        xml += "</Files></Container>";
        edit(xml);
        inside.emplace_back("_manifest_.cix.xml", xml);
        if (extra) inside.emplace_back("2", "not in the index");
        return makeCab(dir + L"\\" + std::to_wstring(made++), inside);
    };
    auto change = [](std::string& xml, const std::string& from, const std::string& to) {
        auto at = xml.find(from);
        if (at == xml.npos) throw std::runtime_error(from);
        xml.replace(at, from.size(), to);
    };
    auto build = [&](const std::string& from, const std::string& to, bool extra = false) { return buildWith([&](std::string& xml) { change(xml, from, to); }, extra); };
    auto refused = [&](const std::wstring& cab, const char* why) {
        CHECK(has(message([&] { addPackage(cab, s, p); }), why));
        CHECK(untouched(s, before));
    };
    auto upper = [](std::string x) { for (auto& ch : x) ch = (char)toupper(ch); return x; };
    const char* format = "The list of files in this update has a format this program does not know.";
    for (auto [from, to] : {std::pair{"<Basis file=\"3\"", "<Basis file=\"4\""}, {"type=\"PA30\"", "type=\"PA31\""}, {"<Basis file=\"3\"/>", "<Other/>"}, {"</Source>", "</Other>"}})
        refused(build(from, to), format);
    refused(build("<Files>", "<Files>", true), format);
    refused(build("\\a.dll", "\\..\\..\\evil.dll"), "path that is not allowed");
    refused(build("name=\"0\"", "name=\"..\\0\""), "path that is not allowed");
    refused(build("<Basis file=\"3\"/>", ""), "b.dll could not be unpacked");
    refused(build(hash("file b"), hash("file c")), "b.dll does not match Microsoft's hash");
    refused(build(hash(deltaA), hash("other")), "a.dll does not match Microsoft's hash");
    // Each stored file once, each target once. These lists have as many entries as the CAB has files
    refused(buildWith([&](std::string& xml) {             // one manifest twice, the other one nowhere
        auto entry = [&](const char* id) { auto at = xml.find(id); return xml.substr(at, xml.find("</File>", at) + 7 - at); };
        change(xml, entry("<File id=\"5\""), entry("<File id=\"2\""));
    }), format);
    refused(build("name=\"" + other + ".manifest\" length", "name=\"" + upper(app) + ".manifest\" length"), format);     // two files for one target
    refused(build("name=\"0\"", "name=\"9\""), format);    // a stored file that is not there
    // An index under a name nobody knows
    auto update = mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000");
    refused(makeCab(dir + L"\\index1", {{"update.mum", update}, {"0", "x"}, {"1", "y"}, {"new.cix.xml", "<Files/>"}}), format);
    refused(makeCab(dir + L"\\index2", {{"update.mum", update}, {app + ".manifest", listing("a.dll", "x")}, {"0", "x"}, {"new.cix.xml", "<Files/>"}}), format);
    refused(makeCab(dir + L"\\nomum", {{"_manifest_.cix.xml", "<Files/>"}, {"0", "x"}}), format);

    for (std::string name : {"sub\\b.dll", "sub/b.dll"}) {    // a / is a \, as in the names of the CAB itself
        auto here = dir + L"\\RS" + std::to_wstring(made);
        fillSource(here);
        RepairSource good(here, p);
        CHECK(message([&] { addPackage(build("sub\\b.dll", name), good, p); }) == "(no Error)");
        auto folder = good.winsxs() + L"\\" + wide(app);
        CHECK(fs::exists(folder + L"\\sub\\b.dll") && text(folder + L"\\a.dll") == "file a" && text(folder + L"\\sub\\b.dll") == "file b");
        auto rows = good.history().rows();
        CHECK(rows.size() == 1 && rows[0].added == 4 && rows[0].skipped == 0);
    }
}

TEST(package_unknown) {                                   // a file nobody understood must not count as loaded
    auto dir = freshDir(L"package_unknown"), root = dir + L"\\RS";
    fillSource(root);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    auto refused = [&](const std::wstring& file) {
        auto m = message([&] { loadFiles({file}, s, p); });
        CHECK(has(m, "1 of 1 file(s) not loaded") && has(m, "holds no Windows update this program knows."));
        CHECK(untouched(s, before));
    };
    auto msu = [&](const std::wstring& name, const wchar_t* part, const std::string& content) {
        putFile(dir + L"\\" + name + L"\\" + part, content);
        packWim(dir + L"\\" + name, dir + L"\\" + name + L".msu");
        return dir + L"\\" + name + L".msu";
    };
    refused(msu(L"noparts", L"NewNames12.0-KB1-x64.wim", "x"));
    refused(msu(L"psfonly", L"Windows11.0-KB1-x64.psf", "x"));
    auto plain = makeCab(dir + L"\\plain", {{"readme.txt", "x"}});
    refused(plain);
    refused(makeCab(dir + L"\\scan", {{"WSUSSCAN.cab", "x"}}));
    refused(makeCab(dir + L"\\nomanifest", {{"update.mum", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000")}, {"readme.txt", "x"}}));      // needed, but without components
    auto bare = small();
    bare.manifests.clear();
    refused(bare.save(dir + L"\\bare"));
    refused(makeCab(dir + L"\\nested", {{"inner.cab", text(plain)}}));
    refused(msu(L"stackonly", L"SSU-26100.1-x64.cab", text(plain)));
}

TEST(package_servicing_stack) {
    auto dir = freshDir(L"package_stack"), root = dir + L"\\RS";
    fillSource(root);
    auto app = comp(L"app", L"26100.3000"), stack = comp(L"stack", L"26100.2999");
    auto patch = small();                                 // app is in both packages: it is loaded once
    patch.stack = makeCab(dir + L"\\ssu", {{"update.mum", mum("Package_for_ServicingStack_2999", "26100.2999.1.1", "KB2999")}, {utf8(stack) + ".manifest", listing("stack.dll", "stack")},
                                           {utf8(stack) + "\\stack.dll", "stack"}, {utf8(app) + ".manifest", listing("app.dll", "the second app")}, {utf8(app) + "\\app.dll", "the second app"}});
    auto file = patch.save(dir);
    Progress p;
    RepairSource s(root, p);
    addPackage(file, s, p);
    CHECK(text(s.winsxs() + L"\\" + app + L"\\app.dll") == "the second app" && text(s.winsxs() + L"\\" + stack + L"\\stack.dll") == "stack");
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].build == L"26100.3000" && rows[0].edition == L"KB3000" && rows[0].added == 4);
    CHECK(s.history().componentsOf(rows.at(0)).names.size() == 2);
}

TEST(package_cancel) {                                    // Review Focus 3, in every phase
    auto dir = freshDir(L"package_cancel"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small().save(dir);
    auto app = utf8(comp(L"app", L"26100.4000"));
    auto cab = makeCab(dir + L"\\cab", {{"update.mum", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000")}, {app + ".manifest", listing("net.dll", "net")}, {app + "\\net.dll", "net"}});
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    auto cancelled = [&](const std::wstring& file) {
        p.cancel = false;
        CHECK_THROWS_AS(addPackage(file, s, p), Cancelled);
        CHECK(p.cancel && untouched(s, before));
    };
    for (std::wstring phase : {HeldFile(patch).realPath(), std::wstring(L"Extracting"), std::wstring(L"Reading manifests"), std::wstring(L"Rebuilding files")}) {
        p.step = [&, phase](const std::wstring& what, uint64_t, uint64_t) { if (what == phase) p.cancel = true; };
        cancelled(patch);
    }
    p.step = nullptr;
    p.log = [&](const std::wstring& m) { if (m == L"Unpacking...") p.cancel = true; };
    cancelled(cab);
    p.log = nullptr;
    for (auto point : {L"write", L"extracted"}) {
        Fault f([&](const std::wstring& at) { if (at == point) p.cancel = true; });
        cancelled(patch);
    }
    p.cancel = true;
    CHECK_THROWS_AS(loadFiles({patch, cab}, s, p), Cancelled);
    {
        Fault f([&](const std::wstring& at) { if (at == L"moved") p.cancel = true; });     // too late: the files are in, so they are recorded
        p.cancel = false;
        CHECK_NOTHROW(addPackage(patch, s, p));
    }
    CHECK(s.inventory().size() == before.size() + 2 && s.history().rows().size() == 1 && !fs::exists(workFolder()));
}

TEST(package_cancel_comparing) {                          // a monthly patch has tens of thousands of files that are here already
    auto dir = freshDir(L"package_comparing"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small();
    auto here = comp(L"here", L"26100.3000");
    patch.manifests[here] = kEmpty;
    for (int i = 0; i < 20; i++) {
        auto name = std::to_wstring(i) + L".txt";
        putFile(root + L"\\WinSxS\\" + here + L"\\" + name, "x");
        patch.pieces.push_back({utf8(here + L"\\" + name), bytes("x")});
    }
    auto file = patch.save(dir);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    int compared = 0;
    Fault f([&](const std::wstring& at) { if (at == L"comparing" && ++compared == 3) p.cancel = true; });
    uint64_t last = 0, all = 0;
    p.step = [&](const std::wstring& what, uint64_t done, uint64_t total) { if (what == L"Comparing files") { CHECK(done > last && done <= total); last = done; all = total; } };
    CHECK_THROWS_AS(addPackage(file, s, p), Cancelled);
    CHECK(compared == 3 && last >= 2 && all >= 20);
    CHECK(untouched(s, before));
}

TEST(package_no_space) {                                  // temp and source on one disk need room for both
    auto dir = freshDir(L"package_no_space"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small().save(dir);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    putFile(root + L"\\_staging\\Windows\\WinSxS\\left\\over.dll", "left over");
    const uint64_t part = fs::space(dir).available / 13 * 8;                   // each share fits, but not both
    char needed[48];
    snprintf(needed, sizeof needed, ": %.1f GB needed", part * 2 / 1073741824.0);
    std::string why;
    Fault f([&](const std::wstring& at) { if (at == L"space") why = message([&] { requireRoom(dir, root, {part, part}); }), throw Error(why); });
    CHECK(message([&] { addPackage(patch, s, p); }) == why && has(why, "There is not enough space on the disk of ") && has(why, needed));
    CHECK(untouched(s, before));
}

TEST(package_disk_full) {                                 // Review Focus 4
    auto dir = freshDir(L"package_disk_full"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small().save(dir);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    Fault f([](const std::wstring& at) { if (at == L"write") throw Error("There is not enough space on the disk"); });
    CHECK(has(message([&] { addPackage(patch, s, p); }), "There is not enough space on the disk"));
    CHECK(untouched(s, before));
}

TEST(package_job_error) {                                 // one bad piece: nothing is copied, not even the good ones
    auto dir = freshDir(L"package_job_error"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small();
    patch.pieces.push_back({utf8(comp(L"new", L"26100.3000")) + "\\good.txt", bytes("good")});
    patch.pieces.push_back({utf8(comp(L"new", L"26100.3000")) + "\\n\\bad.dll", bytes("not a delta at all")});
    patch.manifests[comp(L"new", L"26100.3000")] = "<assembly>" + listed("good.txt", "good") + listed("bad.dll", "bad") + "</assembly>";
    auto file = patch.save(dir);
    Progress p;
    RepairSource s(root, p);
    auto before = s.inventory();
    auto m = message([&] { addPackage(file, s, p); });
    CHECK(has(m, "1 files are not usable, nothing was copied. First: ") && has(m, "\\bad.dll unknown delta format") && m.find("full") == m.npos);
    CHECK(untouched(s, before));
}

// Images of today have no original file any more, only a newer one and the delta that turns it back, and some of them packed
TEST(package_reverse) {
    const std::string first = "the first app, the first app, the first app", middle = "the middle app, the middle app, the middle app", newest = "the newest app, the newest app";
    const std::string same = "what never changed, never changed, never changed", between = "what changed once and then back, changed once";
    const char* newestDigest = "9P5nh/jedUmHsr91Srj8aKUDFXvooOhrgZR0RS2aXp8=", *sameDigest = "lU0S+OU9yRpdMYW5hjoRouI9MeEd5GIOVABwipb/RJk=";                       // as the manifest has them
    CHECK(base64ToHex(newestDigest) == sha256(bytes(newest)) && base64ToHex(sameDigest) == sha256(bytes(same)));
    const auto app = comp(L"app", L"26100.3000"), older = comp(L"app", L"26100.2000");
    Patch patch;
    patch.pieces = {{utf8(app) + "\\f\\sub\\app.dll", withPrefix(makeDelta(first, newest))}};
    patch.manifests = {{app, "<assembly>" + file("sub\\app.dll", newestDigest) + file("same.dll", sameDigest) + "</assembly>"}};
    for (bool packed : {false, true}) {
        auto dir = freshDir(packed ? L"package_reverse_packed" : L"package_reverse"), root = dir + L"\\RS", held = root + L"\\WinSxS\\" + older;
        fillSource(root);
        fs::remove_all(root + L"\\WinSxS\\" + comp(L"app", L"26100.1"));
        auto put = [&](const std::wstring& path, const Bytes& data) { fs::create_directories(fs::path(path).parent_path()); writeFile(path, data); };
        auto store = [&](const std::wstring& name, const std::string& now, const std::string& original) {
            put(held + L"\\" + name, packed ? makeDcs({now.substr(0, 20), now.substr(20)}) : bytes(now));
            put(held + L"\\r\\" + name, withPrefix(makeDelta(now, original)));
        };
        store(L"sub\\app.dll", middle, first);
        store(L"same.dll", between, same);
        auto msu = patch.save(dir);
        Progress p;
        std::string warned;
        p.warn = [&](const std::wstring& m) { warned += utf8(m); };
        RepairSource s(root, p);
        addPackage(msu, s, p);
        auto now = s.winsxs() + L"\\" + app;
        CHECK(warned.empty());
        CHECK(fs::exists(now + L"\\sub\\app.dll") && text(now + L"\\sub\\app.dll") == newest);
        CHECK(fs::exists(now + L"\\same.dll") && text(now + L"\\same.dll") == same);
        CHECK(fs::exists(s.winsxs() + L"\\Manifests\\" + app + L".manifest"));
        auto rows = s.history().rows();
        CHECK(rows.size() == 1 && rows[0].added == 3 && rows[0].skipped == 0);
    }
}

// The image has the very version of the update, but packed: the update makes it whole
TEST(package_own_packed) {
    const std::string newest = "the newest app, the newest app", alone = "a file with no way back, no way back";
    const char* newestDigest = "9P5nh/jedUmHsr91Srj8aKUDFXvooOhrgZR0RS2aXp8=", *aloneDigest = "229MWWEsrVFUuDRksZr0bE7LjqblShyxPuSHoaY9O6k=";
    CHECK(base64ToHex(newestDigest) == sha256(bytes(newest)) && base64ToHex(aloneDigest) == sha256(bytes(alone)));
    auto dir = freshDir(L"package_own_packed"), root = dir + L"\\RS";
    fillSource(root);
    fs::remove_all(root + L"\\WinSxS\\" + comp(L"app", L"26100.1"));
    const auto app = comp(L"app", L"26100.3000"), folder = root + L"\\WinSxS\\" + app;
    const auto manifest = "<assembly>" + file("app.dll", newestDigest) + file("alone.dll", aloneDigest) + "</assembly>";
    putFile(root + L"\\WinSxS\\Manifests\\" + app + L".manifest", manifest);
    fs::create_directories(folder + L"\\r");
    writeFile(folder + L"\\app.dll", makeDcs({newest}));
    writeFile(folder + L"\\r\\app.dll", withPrefix(makeDelta(newest, "the first app")));
    writeFile(folder + L"\\alone.dll", makeDcs({alone}));                      // no delta in r, but it is the file itself
    Patch patch;
    patch.pieces = {{utf8(app) + "\\f\\app.dll", withPrefix(makeDelta("the first app", newest))},
                    {utf8(app) + "\\f\\alone.dll", withPrefix(makeDelta("a file nobody has", alone))}};
    patch.manifests = {{app, manifest}};
    auto msu = patch.save(dir);
    Progress p;
    std::string warned;
    p.warn = [&](const std::wstring& m) { warned += utf8(m); };
    RepairSource s(root, p);
    addPackage(msu, s, p);
    CHECK(text(folder + L"\\app.dll") == newest);
    CHECK(text(folder + L"\\alone.dll") == alone);
    auto rows = s.history().rows();
    CHECK(warned.empty() && rows.size() == 1 && rows[0].added == 0 && rows[0].replaced == 2 && rows[0].skipped == 0);
}

// An update of one version of app, against the original file
static Patch appUpdate(const std::string& version) {
    auto app = comp(L"app", L"26100." + wide(version));
    Patch p;
    p.version = "26100." + version + ".1.1"; p.kb = "KB" + version;
    p.pieces = {{utf8(app) + "\\f\\app.dll", withPrefix(makeDelta("the first app", "the app of " + version))}};
    p.manifests = {{app, listing("app.dll", "the app of " + version)}};
    return p;
}

TEST(package_after_clean_up) {                            // the clean-up keeps the one version that leads back to the original
    auto dir = freshDir(L"package_after_clean_up"), root = dir + L"\\RS";
    fillSource(root);
    fs::remove_all(root + L"\\WinSxS\\" + comp(L"app", L"26100.1"));
    fs::remove(root + L"\\WinSxS\\Manifests\\" + comp(L"app", L"26100.1") + L".manifest");
    auto image = root + L"\\WinSxS\\" + comp(L"app", L"26100.4349");
    putFile(image + L"\\app.dll", "the app of the image");
    fs::create_directories(image + L"\\r");
    writeFile(image + L"\\r\\app.dll", withPrefix(makeDelta("the app of the image", "the first app")));
    Progress p;
    std::string warned;
    p.warn = [&](const std::wstring& m) { warned += utf8(m); };
    RepairSource s(root, p);
    for (std::string version : {"2000", "5000", "6000"}) addPackage(appUpdate(version).save(dir + L"\\" + wide(version)), s, p);
    auto here = [&](const wchar_t* version) { return fs::exists(s.winsxs() + L"\\" + comp(L"app", version) + L"\\app.dll"); };
    CHECK(here(L"26100.2000") && here(L"26100.5000") && here(L"26100.6000"));
    applyKeep(s, planKeep(indexSource(s, p), s.history(), s.family(), {6000}), {6000}, p);
    CHECK(here(L"26100.4349"));
    addPackage(appUpdate("7000").save(dir + L"\\7000"), s, p);
    CHECK(here(L"26100.7000") && text(s.winsxs() + L"\\" + comp(L"app", L"26100.7000") + L"\\app.dll") == "the app of 7000");
    CHECK(warned.empty() && s.history().rows().back().skipped == 0);
}

TEST(package_again) {                                     // left out, then a base comes, then the same update is complete
    auto dir = freshDir(L"package_again"), root = dir + L"\\RS";
    fillSource(root);
    fs::remove_all(root + L"\\WinSxS\\" + comp(L"app", L"26100.1"));
    auto patch = small().save(dir);
    auto older = utf8(comp(L"app", L"26100.2000"));
    auto back = withPrefix(makeDelta("the middle app", "the first app"));
    auto cab = makeCab(dir + L"\\cab", {{"update.mum", mum("Package_for_DotNetRollup", "10.0.9999.1", "KB4000")}, {older + ".manifest", listing("app.dll", "the middle app")},
                                       {older + "\\app.dll", "the middle app"}});
    Progress p;
    std::string warned;
    p.warn = [&](const std::wstring& m) { warned += utf8(m); };
    RepairSource s(root, p);
    addPackage(patch, s, p);
    auto now = s.winsxs() + L"\\" + comp(L"app", L"26100.3000");
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].added == 0 && rows[0].skipped == 1 && has(warned, "1 components were left out") && !fs::exists(now));
    warned.clear();
    addPackage(cab, s, p);
    fs::create_directories(s.winsxs() + L"\\" + wide(older) + L"\\r");       // as an image has it. Updates come without
    writeFile(s.winsxs() + L"\\" + wide(older) + L"\\r\\app.dll", back);
    addPackage(patch, s, p);
    rows = s.history().rows();                            // one row for each file, the update with its new numbers
    CHECK(rows.size() == 2 && rows[0].edition == L"KB4000" && rows[0].added == 2 && rows[0].skipped == 0);
    CHECK(rows.size() == 2 && rows[1].edition == L"KB3000" && rows[1].added == 2 && rows[1].skipped == 0);
    CHECK(warned.empty() && fs::exists(now + L"\\app.dll") && text(now + L"\\app.dll") == "the second app");
    auto list = s.history().componentsOf(rows.back()).names;
    CHECK(list.size() == 1 && *list.begin() == comp(L"app", L"26100.3000"));
}

TEST(package_component_list) {                            // the clean-up later deletes what no list names
    auto dir = freshDir(L"package_list"), root = dir + L"\\RS";
    fillSource(root);
    auto app = comp(L"app", L"26100.3000"), whole = comp(L"whole", L"26100.3000"), gone = comp(L"gone", L"26100.3000"), here = comp(L"here", L"26100.3000");
    auto fresh = comp(L"fresh", L"26100.3000", L"en-US"), french = comp(L"fresh", L"26100.3000", L"fr-FR"), server = comp(L"server", L"26100.3000");
    auto sxs = root + L"\\WinSxS\\";
    putFile(sxs + whole + L"\\w.txt", "complete before");
    putFile(sxs + L"Manifests\\" + whole + L".manifest", kEmpty);
    putFile(sxs + L"Manifests\\" + comp(L"gone", L"26100.1") + L".manifest", kEmpty);
    putFile(sxs + here + L"\\h.dll", "DCS\x01 as a ResetBase image has it");            // loaded before, but the patch cannot make it whole
    putFile(sxs + L"Manifests\\" + here + L".manifest", kEmpty);
    auto f = withPrefix(makeDelta("a file nobody has", "something newer"));
    auto patch = small();
    patch.pieces.push_back({utf8(whole) + "\\w.txt", bytes("complete before")});
    for (auto& c : {gone, here, server}) patch.pieces.push_back({utf8(c) + "\\f\\h.dll", f});
    for (auto& c : {fresh, french}) patch.pieces.push_back({utf8(c) + "\\n\\n.dll", withPrefix(makeDelta("", "new"))});
    for (auto& c : {gone, here, server}) patch.manifests[c] = listing("h.dll", "something newer");
    for (auto& c : {fresh, french}) patch.manifests[c] = listing("n.dll", "new");
    patch.manifests[whole] = kEmpty;
    auto file = patch.save(dir);
    Progress p;
    std::string log;
    p.log = p.warn = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
    std::string debug;
    p.debug = [&](const std::wstring& m) { debug += utf8(m) + "\n"; };
    RepairSource s(root, p);
    addPackage(file, s, p);
    auto rows = s.history().rows();
    CHECK(rows.size() == 1 && rows[0].skipped == 2);      // what the image does not have is said, and does not count as left out
    CHECK(has(log, "\n1 part belongs to features that this image does not have, and 1 to other languages. They are not in the source.\n"));
    CHECK(has(debug, ("Not in this image: " + utf8(server) + "\n").c_str()) && !has(debug, ("Not in this image: " + utf8(gone)).c_str()) && !has(debug, utf8(french).c_str()));
    auto list = s.history().componentsOf(rows.at(0)).names;
    CHECK(list.size() == 4);
    CHECK((std::set<std::wstring>(list.begin(), list.end()) == std::set<std::wstring>{app, whole, here, fresh}));
    CHECK(has(log, "2 components were left out because an older file they build on is missing. Put the KB5043080 MSU in the same folder and run this again. First: amd64_"));
    CHECK(!fs::exists(sxs + gone) && !fs::exists(sxs + L"Manifests\\" + gone + L".manifest") && text(sxs + here + L"\\h.dll").starts_with("DCS"));
}

TEST(package_parts_that_are_not_taken) {
    auto dir = freshDir(L"package_not_taken"), root = dir + L"\\RS";
    fillSource(root);
    auto line = [&](int features, int languages) {
        auto patch = small();
        auto add = [&](const std::wstring& c) { patch.manifests[c] = listing("n.dll", "something newer"); patch.pieces.push_back({utf8(c) + "\\f\\n.dll", withPrefix(makeDelta("a file nobody has", "something newer"))}); };
        for (int i = 0; i < features; i++) add(comp(L"feature" + std::to_wstring(i), L"26100.3000"));
        for (int i = 0; i < languages; i++) add(comp(L"words" + std::to_wstring(i), L"26100.3000", L"de-DE"));
        const auto name = std::to_wstring(features) + L"_" + std::to_wstring(languages);
        auto file = patch.save(dir + L"\\" + name);
        std::string found;
        Progress p;
        p.log = [&](const std::wstring& m) { if (m.find(L"not in the source") != m.npos) found += utf8(m); };
        RepairSource s(root, p);
        addPackage(file, s, p);
        return found;
    };
    CHECK(line(0, 0) == "");
    CHECK(line(2, 0) == "2 parts belong to features that this image does not have. They are not in the source.");
    CHECK(line(0, 1) == "1 part belongs to other languages. It is not in the source.");
    CHECK(line(3, 1200) == "3 parts belong to features that this image does not have, and 1,200 to other languages. They are not in the source.");
}

TEST(package_hints) {
    auto dir = freshDir(L"package_hints");
    auto warning = [&](const std::wstring& family, const std::string& kb, const wchar_t* image = nullptr) {
        auto root = dir + L"\\RS" + family + wide(kb) + (image ? image : L"");
        fillSource(root, family);
        Patch patch;
        patch.version = utf8(family) + ".3000.1.1"; patch.kb = kb;
        patch.pieces = {{utf8(comp(L"app", family + L".3000")) + "\\f\\other.dll", kNewApp}};
        patch.manifests = {{comp(L"app", family + L".3000"), listing("other.dll", "the second app")}};
        auto file = patch.save(dir + L"\\" + family + wide(kb) + (image ? image : L""));
        Progress p;
        std::string log;
        p.warn = [&](const std::wstring& m) { log += utf8(m) + "\n"; };
        RepairSource s(root, p);
        if (image) s.history().add({image, L"Professional", L"", 1, 0, 0, L"0", L"D:\\x.iso", L"guid/1"}, {});
        addPackage(file, s, p);
        CHECK(s.history().rows().back().build == family + L".3000");
        return log;
    };
    CHECK(has(warning(L"26100", "KB5043080"), "KB5043080 is loaded, so the original 26100.1 file is what is missing. Load a WIM or ISO that still has it (not cleaned with ResetBase), then run this again. First: "));
    auto other = warning(L"28000", "KB1");
    CHECK(has(other, "An older file these build on is missing. Load an ISO or WIM that still has it, then add this patch again. First: ") && other.find("KB5043080") == other.npos);
    // The image is the original one: there is no better one to ask for
    for (auto text : {warning(L"26100", "KB5043080", L"26100.1"), warning(L"22621", "KB1", L"22621.1")}) CHECK(has(text, "This image is the original one, so no other image has it either. First: ") && text.find("Load a") == text.npos);
    CHECK(has(warning(L"26100", "KB5043080", L"26100.4349"), "Load a WIM or ISO that still has it"));
    CHECK(has(warning(L"26100", "KB1", L"26100.1"), "Put the KB5043080 MSU in the same folder"));
}

TEST(package_refusals) {
    auto dir = freshDir(L"package_refusals");
    auto patch = small().save(dir);
    Progress p;
    {
        RepairSource empty(dir + L"\\Empty", p);
        CHECK(has(message([&] { addPackage(patch, empty, p); }), "The repair source is empty. Load a WIM or ISO of this Windows version first, so there is something to update."));
        CHECK(untouched(empty, {}));
    }
    fillSource(dir + L"\\RS");
    RepairSource s(dir + L"\\RS", p);
    auto before = s.inventory();
    auto other = small();
    other.version = "28000.3000.1.1";
    auto file = other.save(dir + L"\\other");
    CHECK(has(message([&] { addPackage(file, s, p); }), "This update is for 28000, a different Windows family than 10.0.26100. Use a separate repair source folder for it."));
    auto arm = makeCab(dir + L"\\arm", {{"update.mum", "<assembly><assemblyIdentity name=\"x\" version=\"26100.1.1.1\" processorArchitecture=\"arm64\" /></assembly>"}});
    CHECK(has(message([&] { addPackage(arm, s, p); }), "This update is for arm64, not x64."));
    CHECK(untouched(s, before));
}

TEST(package_old_work_folders) {
    auto dir = freshDir(L"package_work"), root = dir + L"\\RS";
    fillSource(root);
    auto patch = small().save(dir);
    putFile(dir + L"\\keep\\mine.txt", "mine");
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION ended{};                          // its handle stays open, so nobody else gets its number
    wchar_t command[] = L"cmd.exe /c exit";
    CHECK(CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &ended));
    WaitForSingleObject(ended.hProcess, INFINITE);
    auto old = kTemp + std::to_wstring(ended.dwProcessId), longer = old + L"x";
    auto parent = kTemp + L"4";                           // the System process always runs
    auto lookalike = kTemp + L"0" + std::to_wstring(ended.dwProcessId), link = kTemp + L"4294967288";
    for (auto& f : {old, longer, parent, lookalike}) putFile(f + L"\\p\\left.over", "x");
    auto junction = [&](const std::wstring& from) { _wsystem((L"mklink /J \"" + from + L"\" \"" + dir + L"\\keep\" >nul").c_str()); CHECK(fs::exists(from + L"\\mine.txt")); };
    junction(old + L"\\p\\link"); junction(link);
    Progress p;
    RepairSource s(root, p);
    addPackage(patch, s, p);
    CHECK(!fs::exists(old) && !fs::exists(workFolder()));
    CHECK(fs::exists(longer) && fs::exists(parent) && fs::exists(lookalike) && fs::exists(link));       // not ours, or still in use
    CHECK(fs::exists(dir + L"\\keep\\mine.txt"));         // links are not followed
    RemoveDirectoryW(link.c_str());
    for (auto& f : {old, longer, parent, lookalike}) fs::remove_all(f);
    CloseHandle(ended.hProcess); CloseHandle(ended.hThread);
}

TEST(package_peek) {
    auto dir = freshDir(L"package_peek");
    Progress p;
    auto content = [](const std::wstring& file) { auto b = readFile(file); return std::string(b.begin(), b.end()); };
    auto dated = [](std::string m, const char* type) {
        m.replace(m.find("<assembly>"), 10, "<assembly creationTimeStamp=\"2026-12-04T19:35:26Z\">");
        return m.replace(m.find("\"Update\""), 8, std::string("\"") + type + "\"");
    };
    auto patch = small();
    patch.stamp = " creationTimeStamp=\"2026-12-09T19:19:12Z\"";
    patch.stack = makeCab(dir + L"\\ssu", {{"update.mum", mum("Package_for_ServicingStack_2999", "26100.2999.1.1", "KB2999")}, {"x.manifest", "m"}});
    auto file = patch.save(dir);
    auto u = peekUpdate(file, 26100, p);
    CHECK(u.file == file && u.kb == L"KB3000" && u.version == L"26100.3000.1.1" && u.package == L"Package_for_RollupFix" && u.ubr == 3000 && u.size == fs::file_size(file) && u.needed && !u.dotnet);
    CHECK(u.title == L"2026-12 Windows 11 Update" && u.date == L"2026-12-09");

    std::string parent = "<parent buildCompare=\"EQ\"><assemblyIdentity name=\"Microsoft-Windows-CoreEdition\" version=\"10.0.26100.1\" /></parent>";
    auto net = makeCab(dir + L"\\net", {{"update.mum", dated(mum("Package_for_DotNetRollup_481", "10.0.9366.1", "KB4000", parent), "Security Update")}, {"x.manifest", "m"}});
    auto msu = makeCab(dir + L"\\netmsu", {{"WSUSSCAN.cab", "not looked at"}, {"net.cab", content(net)}});
    for (auto& f : {net, msu}) {
        u = peekUpdate(f, 26100, p);
        CHECK(u.kb == L"KB4000" && u.version == L"10.0.9366.1" && u.package == L"Package_for_DotNetRollup_481" && u.dotnet && u.needed && u.ubr == 0 && u.title == L"2026-12 .NET Framework Security Update" && u.date == L"2026-12-04");
        CHECK(has(message([&] { peekUpdate(f, 28000, p); }), "This update is for 26100, a different Windows family than 10.0.28000."));
    }
    // Those for 26H2 can name its own build
    parent.replace(parent.find("26100"), 5, "26300");
    CHECK(message([&] { CHECK(peekUpdate(makeCab(dir + L"\\net26", {{"update.mum", mum("Package_for_DotNetRollup_481", "10.0.9366.1", "KB4001", parent)}, {"x.manifest", "m"}}), 26100, p).kb == L"KB4001"); }) == "(no Error)");
    CHECK(!peekUpdate(makeCab(dir + L"\\safe", {{"update.mum", mum("Package_for_SafeOSDU", "26100.5000.1.1", "KB5000")}}), 26100, p).needed);

    CHECK(has(message([&] { peekUpdate(file, 28000, p); }), "This update is for 26100, a different Windows family than 10.0.28000."));
    auto arm = mum("Package_for_RollupFix", "26100.3000.1.1", "KB3000");
    arm.replace(arm.find("amd64"), 5, "arm64");
    CHECK(has(message([&] { peekUpdate(makeCab(dir + L"\\arm", {{"update.mum", arm}}), 26100, p); }), "This update is for arm64, not x64."));
    CHECK(has(message([&] { peekUpdate(makeCab(dir + L"\\other", {{"readme.txt", "x"}}), 26100, p); }), "holds no Windows update"));
    putFile(dir + L"\\text.msu", "just text");
    CHECK(has(message([&] { peekUpdate(dir + L"\\text.msu", 26100, p); }), "Not an MSU or CAB file"));
    CHECK(message([&] { peekUpdate(dir + L"\\missing.msu", 26100, p); }) != "(no Error)");

    fs::create_directories(workFolder());                 // of a load that runs meanwhile
    peekUpdate(net, 26100, p);
    CHECK(fs::exists(workFolder()));
    fs::remove(workFolder());
    p.cancel = true;
    CHECK_THROWS_AS(peekUpdate(file, 26100, p), Cancelled);
    for (auto& e : fs::directory_iterator(fs::temp_directory_path())) CHECK(!e.path().wstring().starts_with(workFolder()));
}
