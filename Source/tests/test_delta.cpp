#include "fakes.h"
#include "delta.h"
#include <psapi.h>
#include <algorithm>
#include <random>
#include <string_view>
using namespace forge;
namespace fs = std::filesystem;

static std::string text(const std::wstring& path) { auto b = readFile(path); return {b.begin(), b.end()}; }
static bool exists(const std::wstring& path) { return fs::exists(longPath(path)); }


// An update file made of pieces; a job reads one piece
struct Update {
    std::wstring file;
    Bytes blob = Bytes(7, 0xEE);
    explicit Update(std::wstring f) : file(std::move(f)) {}
    Job add(const Bytes& piece, Kind kind, const std::wstring& target, std::string_view finalContent) {
        Job j;
        j.source = file; j.offset = blob.size(); j.length = (uint32_t)piece.size(); j.packedHash = sha256(piece);
        j.kind = kind; j.target = target; j.finalHash = sha256(bytes(finalContent));
        blob.insert(blob.end(), piece.begin(), piece.end());
        return j;
    }
    void save() const { writeFile(file, blob); }
};

TEST(delta_apply) {
    auto delta = makeDelta("the older text", "the newer text");
    auto got = applyDelta(bytes("the older text"), delta);
    CHECK(got && *got == bytes("the newer text"));
    CHECK(!applyDelta(bytes("not the base"), delta));
    CHECK(!applyDelta({}, delta));
    CHECK(!applyDelta(bytes("the older text"), bytes("garbage that is no delta")));
    auto fresh = applyDelta({}, makeDelta("", "from nothing"));
    CHECK(fresh && *fresh == bytes("from nothing"));
}

TEST(delta_kinds) {
    auto dir = freshDir(L"delta_kinds");
    putFile(dir + L"\\b1", "not this one");
    putFile(dir + L"\\b2", "the older text");
    putFile(dir + L"\\b3", "same text");
    Update u(dir + L"\\update.bin");
    auto out = [&](const wchar_t* name) { return dir + L"\\out\\sub\\" + name; };

    std::vector<Job> jobs;
    jobs.push_back(u.add(bytes("whole file"), Kind::Whole, out(L"whole"), "whole file"));
    jobs.back().fileHash = sha256(bytes("whole file"));
    jobs.push_back(u.add(makeDelta("", "packed file"), Kind::Whole, out(L"packed"), "packed file"));
    jobs.back().unpack = true; jobs.back().fileHash = sha256(bytes("packed file"));
    jobs.push_back(u.add(withPrefix(makeDelta("", "from nothing")), Kind::NoBase, out(L"nobase"), "from nothing"));
    jobs.push_back(u.add(withPrefix(makeDelta("the older text", "the newer text")), Kind::NeedsBase, out(L"needs"), "the newer text"));
    jobs.back().bases = {{dir + L"\\b1"}, {dir + L"\\b2"}};               // only the second fits
    Job same; same.kind = Kind::Unchanged; same.target = out(L"same"); same.finalHash = sha256(bytes("same text"));
    same.bases = {{dir + L"\\b1"}, {dir + L"\\b3"}};
    jobs.push_back(same);
    same.target = out(L"unsame"); same.finalHash = sha256(bytes("other text"));    // no base has this hash
    jobs.push_back(same);
    jobs.push_back(u.add(withPrefix(makeDelta("the older text", "the newer text")), Kind::NeedsBase, out(L"nofit"), "the newer text"));
    jobs.back().bases = {{dir + L"\\b1"}};
    u.save();

    Progress progress;
    int steps = 0;
    progress.step = [&](const std::wstring&, uint64_t, uint64_t) { steps++; };
    runJobs(jobs, progress);

    CHECK(steps == (int)jobs.size());
    const char* want[] = {"whole file", "packed file", "from nothing", "the newer text", "same text"};
    for (int i = 0; i < 5; i++) {
        CHECK(jobs[i].error.empty() && !jobs[i].baseMissing);
        CHECK(text(jobs[i].target) == want[i]);
        CHECK(jobs[i].size == strlen(want[i]));
    }
    for (int i : {5, 6}) {                                             // no error, but the caller must look elsewhere for a base
        CHECK(jobs[i].error.empty() && jobs[i].baseMissing);
        CHECK(!exists(jobs[i].target));
    }
}

// Can be packed, but no text helps to make a delta for another one
static std::string randomText(unsigned seed, size_t size) { std::mt19937 r(seed); std::string all; while (all.size() < size) all += "abcd"[r() % 4]; return all; }

TEST(delta_reverse) {                                     // the original is gone, but a newer file can be turned back into it
    auto dir = freshDir(L"delta_reverse");
    const auto original = randomText(1, 9000), middle = randomText(2, 9500), newest = "new" + original + "new";
    auto put = [&](const wchar_t* name, const Bytes& data) { writeFile(dir + L"\\" + name, data); return dir + L"\\" + name; };
    auto plain = put(L"original", bytes(original)), newer = put(L"middle", bytes(middle)), back = put(L"back", withPrefix(makeDelta(middle, original)));
    auto packed = put(L"packed", makeDcs({original.substr(0, 4000), original.substr(4000)}));
    auto packedNewer = put(L"packednewer", makeDcs({middle.substr(0, 4000), middle.substr(4000, 7), middle.substr(4007)}));       // the one in the middle is stored
    auto other = put(L"other", bytes("a file that has nothing to do with it"));
    auto wrong = put(L"wrong", withPrefix(makeDelta("yet another file", original))), garbage = put(L"garbage", bytes("xxxxPA30 and then garbage"));
    auto noDelta = put(L"nodelta", bytes("not a delta")), empty = put(L"empty", {});
    auto cut = makeDcs({original});
    cut.resize(cut.size() - 1);
    auto damaged = put(L"damaged", cut);

    Update u(dir + L"\\update.bin");
    const auto forward = withPrefix(makeDelta(original, newest));
    std::vector<Job> jobs;
    auto needs = [&](std::vector<Base> bases) {
        jobs.push_back(u.add(forward, Kind::NeedsBase, dir + L"\\out\\sub\\" + std::to_wstring(jobs.size()), newest));
        jobs.back().bases = std::move(bases);
    };
    auto unchanged = [&](std::vector<Base> bases) {
        Job j;
        j.kind = Kind::Unchanged; j.target = dir + L"\\out\\sub\\" + std::to_wstring(jobs.size()); j.finalHash = sha256(bytes(original)); j.bases = std::move(bases);
        jobs.push_back(j);
    };
    auto missing = dir + L"\\missing";
    for (auto& bases : std::vector<std::vector<Base>>{
             {{newer, back}}, {{packed}}, {{packedNewer, back}}, {{plain}}, {{newer, back}, {plain}}, {{plain, wrong}},
             {{other, back}, {damaged, back}, {newer, wrong}, {newer, back}}, {{newer, missing}, {newer, back}}}) { needs(bases); unchanged(bases); }
    const size_t good = jobs.size();
    for (auto& bases : std::vector<std::vector<Base>>{
             {{newer}}, {{newer, wrong}}, {{newer, garbage}}, {{newer, noDelta}}, {{newer, empty}}, {{newer, missing}}, {{packedNewer, wrong}}, {{other, back}}, {{damaged}}, {{damaged, back}}, {{empty, back}}}) { needs(bases); unchanged(bases); }
    u.save();
    Progress progress;
    runJobs(jobs, progress);
    for (size_t i = 0; i < jobs.size(); i++) {
        auto& j = jobs[i];
        const bool right = j.error.empty() && j.baseMissing == (i >= good) && exists(j.target) == (i < good) &&
                           (i >= good || (text(j.target) == (j.kind == Kind::NeedsBase ? newest : original) && j.size == text(j.target).size()));
        CHECK(right);
        if (!right) printf("  job %zu %s\n", i, j.error.c_str());
    }
}

TEST(delta_wrong_base) {                                  // a delta without a hash accepts any base: the manifest says which one is right
    auto dir = freshDir(L"delta_wrong_base");
    const auto original = randomText(1, 9000), other = randomText(2, 9000), newest = "new" + original + "new";
    putFile(dir + L"\\wrong", other);
    putFile(dir + L"\\right", original);
    const auto delta = makeDelta(original, newest, 0);
    auto taken = applyDelta(bytes(other), delta);
    CHECK(taken && *taken != bytes(newest));              // else this test shows nothing
    Update u(dir + L"\\update.bin");
    std::vector<Job> jobs;
    for (auto& bases : std::vector<std::vector<Base>>{{{dir + L"\\wrong"}, {dir + L"\\right"}}, {{dir + L"\\wrong"}}}) {
        jobs.push_back(u.add(withPrefix(delta), Kind::NeedsBase, dir + L"\\out" + std::to_wstring(jobs.size()), newest));
        jobs.back().bases = bases;
    }
    u.save();
    Progress progress;
    runJobs(jobs, progress);
    CHECK(jobs[0].error.empty() && !jobs[0].baseMissing && exists(jobs[0].target) && text(jobs[0].target) == newest);
    CHECK(jobs[1].error.empty() && jobs[1].baseMissing && !exists(jobs[1].target));
}

TEST(delta_unpack) {
    auto peak = [] { PROCESS_MEMORY_COUNTERS m{}; GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m); return m.PeakPagefileUsage; };
    const auto before = peak();
    const auto a = randomText(1, 1000), b = randomText(2, 900);
    const std::string c = "as it is";
    const auto dcs = makeDcs({a, c, b});
    CHECK(dcs.size() < 1200);                             // so two of them are really compressed
    CHECK(unpackStored(dcs) == bytes(a + c + b));
    CHECK(unpackStored(makeDcs({c})) == bytes(c));
    for (auto other : {"", "DC", "plain text", "DCD\x01 is another way to pack"}) CHECK(unpackStored(bytes(other)) == bytes(other));

    for (size_t n = 4; n < dcs.size(); n++) CHECK(!unpackStored(Bytes(dcs.begin(), dcs.begin() + n)));
    auto longer = dcs;
    longer.push_back(0);
    CHECK(!unpackStored(longer));
    // Each number of the header and of the first two blocks
    uint32_t first;
    memcpy(&first, &dcs[12], 4);
    for (size_t at : {(size_t)4, (size_t)8, (size_t)12, (size_t)16, (size_t)16 + first, (size_t)20 + first}) {
        uint32_t right;
        memcpy(&right, &dcs[at], 4);
        for (uint32_t lie : {0u, 1u, 3u, 4u, right - 1, right + 1, 0x3FFFFFFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFBu, 0xFFFFFFFFu}) {
            if (lie == right) continue;
            auto bad = dcs;
            memcpy(&bad[at], &lie, 4);
            CHECK(!unpackStored(bad));
        }
    }
    // LZMS has no checksum: other content is found by its hash later
    for (size_t at = 20; at < dcs.size(); at++) {
        auto bad = dcs;
        bad[at] ^= 0x55;
        auto got = unpackStored(bad);
        CHECK(!got || got->size() == a.size() + b.size() + c.size());
    }
    // A header that lies in all places alike must not get the memory it asks for
    for (size_t claimed : {(size_t)1 << 30, (size_t)0xFFFFFFFF}) {
        Bytes bad = bytes("DCS\x01");
        putNumber(bad, 1); putNumber(bad, claimed); putNumber(bad, 4 + 100); putNumber(bad, claimed);
        bad.resize(bad.size() + 100, 0x5A);
        CHECK(!unpackStored(bad));
    }
    CHECK(peak() - before < 100u << 20);
}

TEST(delta_bad) {
    auto dir = freshDir(L"delta_bad");
    Update u(dir + L"\\update.bin");
    auto out = [&](const wchar_t* name) { return dir + L"\\out\\" + name; };
    std::vector<Job> jobs;
    jobs.push_back(u.add(bytes("some file"), Kind::Whole, out(L"packedhash"), "some file"));
    jobs.back().packedHash = sha256(bytes("other"));
    jobs.push_back(u.add(bytes("some file"), Kind::Whole, out(L"finalhash"), "other"));
    jobs.push_back(u.add(makeDelta("", "packed file"), Kind::Whole, out(L"filehash"), "packed file"));
    jobs.back().unpack = true; jobs.back().fileHash = sha256(bytes("other"));
    jobs.push_back(u.add(bytes("garbage, not packed"), Kind::Whole, out(L"unpack"), "x"));
    jobs.back().unpack = true;
    jobs.push_back(u.add(bytes("not a delta at all"), Kind::NoBase, out(L"format"), "x"));
    jobs.push_back(u.add(bytes("xxxxPA30 and then garbage"), Kind::NoBase, out(L"rebuild"), "x"));
    jobs.push_back(u.add(bytes("some file"), Kind::Whole, out(L"short"), "some file"));
    jobs.back().length += 100;                                         // the update ends before the piece does
    jobs.push_back(u.add(bytes("some file"), Kind::Whole, out(L"nosource"), "some file"));
    jobs.back().source = dir + L"\\missing.bin";
    u.save();

    Progress progress;
    runJobs(jobs, progress);

    const char* want[] = {"does not match Microsoft's hash", "rebuilt file does not match the hash in its manifest",
                          "unpacked file does not match Microsoft's hash", "could not be unpacked", "unknown delta format",
                          "could not be rebuilt", "update file is cut short"};
    for (int i = 0; i < 7; i++) CHECK(jobs[i].error == want[i]);
    CHECK(!jobs[7].error.empty());
    for (auto& j : jobs) CHECK(!exists(j.target));
}

TEST(delta_cancel) {
    auto dir = freshDir(L"delta_cancel");
    Update u(dir + L"\\update.bin");
    std::vector<Job> jobs{u.add(bytes("some file"), Kind::Whole, dir + L"\\out", "some file")};
    u.save();
    Progress progress;
    progress.cancel = true;
    CHECK_THROWS_AS(runJobs(jobs, progress), Cancelled);
    CHECK(!exists(jobs[0].target));
}

// --- manifests ---

static const std::string kFf = std::string(40, '/') + "//8=";          // base64 of 32 bytes of 0xFF
static const std::string kFfHex(64, 'F');

static void checkParsed(const std::optional<Manifest>& m) {
    CHECK(m.has_value());
    if (!m) return;
    CHECK(m->name == L"My-Comp&X");
    CHECK(m->files.size() == 4);
    CHECK(m->files.at(L"A.DLL") == kFfHex);                            // names compare without case
    CHECK(m->files.at(L"it's & that.txt").empty());                    // self-closing: no hash
    CHECK(m->files.at(L"short.bin").empty());                          // 3 bytes, not 32
    CHECK(m->files.at(L"nohash.txt").empty());
    CHECK(!m->files.contains(L"zzz"));                                 // sourcename is not name
}

static const std::string kXml =
    "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"My-Comp&amp;X\" version=\"1\"/>"
    "<file name=\"a.dll\" destinationPath=\"x\"><hash><dsig:DigestValue>" + kFf + "</dsig:DigestValue></hash></file>"
    "<file name=\"it&apos;s &amp; that.txt\" />"
    "<file sourcename=\"zzz\" name=\"short.bin\"><hash><dsig:DigestValue>AAAA</dsig:DigestValue></hash></file>"
    "<files><file name=\"nohash.txt\"></file></files></assembly>";

TEST(manifest_parse) {
    auto dir = freshDir(L"manifest_parse");
    putFile(dir + L"\\plain.manifest", kXml);
    checkParsed(readManifest(dir + L"\\plain.manifest", {}));

    // Stored manifests are "DCM" + a delta against one fixed manifest
    std::string base = "<assembly><assemblyIdentity name=\"base\"/></assembly>";
    auto packed = makeDelta(base, kXml);
    packed.insert(packed.begin(), {'D', 'C', 'M', 1});
    writeFile(dir + L"\\packed.manifest", packed);
    checkParsed(readManifest(dir + L"\\packed.manifest", bytes(base)));
    CHECK(!readManifest(dir + L"\\packed.manifest", bytes("another base")));
    putFile(dir + L"\\bad.manifest", std::string("DCM\x01") + "this is not a delta");
    CHECK(!readManifest(dir + L"\\bad.manifest", bytes(base)));
    CHECK(!readManifest(dir + L"\\missing.manifest", bytes(base)));
}

TEST(manifest_real) {
    // The newest servicing stack has the base the stored manifests are made against
    std::wstring wcp;
    unsigned best[4] = {};
    for (auto& e : fs::directory_iterator(L"C:\\Windows\\WinSxS")) {
        auto name = e.path().filename().wstring();
        unsigned v[4] = {};
        if (!name.starts_with(L"amd64_microsoft-windows-servicingstack_")) continue;
        if (swscanf_s(name.c_str() + name.find(L"_10.") + 1, L"%u.%u.%u.%u", v, v + 1, v + 2, v + 3) != 4) continue;
        if (!fs::exists(e.path() / L"wcp.dll") || !std::lexicographical_compare(best, best + 4, v, v + 4)) continue;
        std::copy(v, v + 4, best);
        wcp = (e.path() / L"wcp.dll").wstring();
    }
    CHECK(!wcp.empty());
    auto base = manifestBase(wcp);
    CHECK(base.size() > 1000);
    CHECK_THROWS(manifestBase(L"C:\\Windows\\System32\\notepad.exe"));         // no manifest base inside
    CHECK_THROWS(manifestBase(L"C:\\no\\such\\wcp.dll"));

    auto fixtures = wide(FIXTURE_DIR);
    std::replace(fixtures.begin(), fixtures.end(), L'/', L'\\');            // CMake writes it with /, which \\?\ paths do not accept
    auto m = readManifest(fixtures + L"\\amd64_microsoft-windows-c...appxmain.resources_31bf3856ad364e35_10.0.26100.9818_en-us_2e60fe2780717adc.manifest", base);
    CHECK(m.has_value());
    CHECK(m && NoCaseEqual{}(m->name, L"microsoft-windows-cloudexperiencehost.appxmain.resources"));
}

// A manifest with one file whose digest text is given
static std::optional<Manifest> withDigest(const std::wstring& dir, const std::string& digest) {
    putFile(dir + L"\\d.manifest", "<assembly><assemblyIdentity name=\"n\"/><file name=\"a.dll\"><hash><dsig:DigestValue>" + digest + "</dsig:DigestValue></hash></file></assembly>");
    return readManifest(dir + L"\\d.manifest", {});
}

TEST(manifest_digest) {
    auto dir = freshDir(L"manifest_digest");
    for (auto good : {kFf, "\r\n  " + kFf + "\n", kFf.substr(0, 20) + "\r\n " + kFf.substr(20)}) {          // whitespace is ignored, as in the script
        auto m = withDigest(dir, good);
        CHECK(m && m->files.at(L"a.dll") == kFfHex);
    }
    // A digest that is there but not Base64 must not pass as "no hash": the file would then be taken without its check
    CHECK(!withDigest(dir, kFf.substr(0, 10) + "!!" + kFf.substr(12)));
    CHECK(!withDigest(dir, kFf.substr(0, kFf.size() - 1)));
    CHECK(!withDigest(dir, kFf + "AAAA?"));
    auto none = withDigest(dir, "");
    CHECK(none && none->files.at(L"a.dll").empty());
    auto other = withDigest(dir, "AAAA");                                       // valid, but not 32 bytes
    CHECK(other && other->files.at(L"a.dll").empty());
}

TEST(manifest_slow) {
    auto dir = freshDir(L"manifest_slow");
    std::string xml = "<assembly><assemblyIdentity name=\"n\"/>";
    while (xml.size() < 2000000) xml += "<file name=\"a.dll\">";               // never closed
    putFile(dir + L"\\s.manifest", xml);
    auto t0 = GetTickCount64();
    CHECK(readManifest(dir + L"\\s.manifest", {}).has_value());
    CHECK(GetTickCount64() - t0 < 1000);
}

TEST(delta_range) {
    auto dir = freshDir(L"delta_range");
    putFile(dir + L"\\update.bin", "0123456789");
    std::vector<Job> jobs;
    for (int i = 0; i < 16; i++) {
        Job j; j.source = dir + L"\\update.bin"; j.kind = Kind::Whole; j.target = dir + L"\\out" + std::to_wstring(i);
        if (i % 2) { j.offset = UINT64_MAX - 2; j.length = 5; }
        else { j.offset = 4; j.length = 0xFFFFFFFF; }                        // must not allocate 4 GB to find that out
        jobs.push_back(j);
    }
    Progress progress;
    auto t0 = GetTickCount64();
    runJobs(jobs, progress);
    CHECK(GetTickCount64() - t0 < 1000);
    for (auto& j : jobs) { CHECK(j.error == "update file is cut short"); CHECK(!exists(j.target)); }
}

TEST(delta_cancel_running) {
    auto dir = freshDir(L"delta_cancel_running");
    Update u(dir + L"\\update.bin");
    std::vector<Job> jobs;
    for (int i = 0; i < 3000; i++) jobs.push_back(u.add(bytes("some file"), Kind::Whole, dir + L"\\out\\" + std::to_wstring(i), "some file"));
    u.save();
    Progress progress;
    int steps = 0;
    progress.step = [&](const std::wstring&, uint64_t, uint64_t) { if (++steps == 3) progress.cancel = true; };   // called from a worker thread
    CHECK_THROWS_AS(runJobs(jobs, progress), Cancelled);

    // Once Cancelled is thrown no thread may still be working
    auto count = [&] { size_t n = 0; for (auto& e : fs::directory_iterator(longPath(dir + L"\\out"))) { (void)e; n++; } return n; };
    size_t after = count();
    CHECK(after >= 3 && after < jobs.size());
    Sleep(300);
    CHECK(count() == after);
}
