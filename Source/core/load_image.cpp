// Loading one WIM or ESD: a port of the script's Add-Image
#include "components.h"
#include "iso.h"
#include "loader.h"
#include "wim.h"
#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

namespace forge {

namespace {

using NameSet = std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual>;

const std::wstring kStore = L"\\Windows\\WinSxS";
// per-machine state, not repair content
const NameSet kSkip{L"Backup", L"FileMaps", L"Fusion", L"FusionDiff", L"InstallTemp", L"Temp", L"migration.xml", L"pending.xml"};

bool same(const std::wstring& a, const wchar_t* b) { return NoCaseEqual()(a, b); }

struct Store { FileMap files; NameSet components; uint32_t family = 0; };

Store readStore(const Wim& wim, int index) {
    Store s;
    for (auto& e : wim.list(index, kStore)) {
        std::wstring rel = e.path.substr(kStore.size() + 1);
        if (!isSafeRelative(rel)) throw Error("This image holds a path that is not allowed: " + utf8(rel));
        size_t cut = rel.find(L'\\');
        std::wstring top = rel.substr(0, cut);
        if (kSkip.contains(top)) continue;
        if (!e.directory) {
            s.files.emplace(rel, e.size);
            // Some components have a manifest but no folder
            if (cut != rel.npos && same(top, L"Manifests") && same(rel.substr(rel.size() - 9), L".manifest")) s.components.insert(rel.substr(cut + 1, rel.size() - cut - 10));
        }
        else if (auto c = cut == rel.npos ? parseComponent(rel) : std::nullopt) {
            s.components.insert(rel);
            uint32_t f = ntdllFamily(*c);
            if (f && s.family && f != s.family) throw Error("This image holds two Windows families (" + std::to_string(s.family) + " and " + std::to_string(f) + ").");
            if (f) s.family = f;
        }
    }
    return s;
}

void checkFamily(uint32_t image, uint32_t source) {
    if (source && image != source)
        throw Error("This image is from a different Windows family than 10.0." + std::to_string(source) + ". Use a separate repair source folder for it.");
    if (!supportedFamily(image)) throw Error("This image is of a Windows version that is not supported, or its version cannot be read.");
}

// Extracts to staging, verifies, then moves into place. Whatever goes wrong before the move, the source stays as it was.
MoveResult bringIn(Wim& wim, int index, const FileMap& need, const FileMap& have, RepairSource& source, Progress& progress) {
    uint64_t bytes = 0;
    std::vector<std::wstring> paths;
    for (auto& [rel, size] : need) { bytes += size; paths.push_back(joinPath(kStore, rel)); }
    try {
        source.newStaging();                              // first: what a killed load left there can be many GB
        requireSpace(source.root(), bytes + (1ull << 30));
        faultPoint(L"write");
        wim.extract(index, paths, joinPath(source.root(), L"_staging"));
        faultPoint(L"extracted");
        // wimlib checks each file's SHA-1 while extracting; this catches anything that did not reach the disk whole
        auto got = filesUnder(source.staged());
        size_t bad = 0;
        std::wstring first;
        for (auto& [rel, size] : need)
            if (auto it = got.find(rel); (it == got.end() || it->second != size) && !bad++) first = rel;
        if (bad) throw Error(std::to_string(bad) + " files did not extract properly, nothing was copied. First: " + utf8(first));
        progress.check();                                 // the last chance to cancel
        return source.moveStaged(need, have);
    }
    catch (...) {
        source.dropStaging(&progress);
        throw;
    }
}

void requireX64(const WimImage& image) { if (image.arch != L"9") throw Error("This image is not x64."); }

// For the ways without a question. The window asks before it loads such an image
void requireUpdated(const WimImage& image) {
    requireX64(image);
    if (image.spBuild <= 1) throw Error("Image is " + std::to_string(image.build) + "." + std::to_string(image.spBuild) + ", so its updates were not applied. Check the convert folder for an ErrorLog file.");
}

std::vector<WimImage> wantedImages(const Wim& wim, const std::wstring& shownAs) {
    auto images = wim.images();
    std::erase_if(images, [](const WimImage& i) { return !same(i.edition, L"Professional") && !same(i.edition, L"Enterprise"); });
    if (images.empty()) throw Error("No Pro or Enterprise edition in " + utf8(shownAs));
    return images;
}

void loadOne(Wim& wim, const WimImage& image, const std::wstring& shownAs, RepairSource& source, Progress& progress) {
    auto log = [&](const std::wstring& text) { if (progress.log) progress.log(text); };
    std::wstring build = std::to_wstring(image.build) + L"." + std::to_wstring(image.spBuild), id = wim.guid() + L"/" + std::to_wstring(image.index);
    log(image.edition + L" " + build + L" (index " + std::to_wstring(image.index) + L") from " + shownAs);
    if (source.history().isLoaded(id, build)) return log(L"Already loaded, skipped");
    requireX64(image);

    auto store = readStore(wim, image.index);
    checkFamily(store.family, source.family());
    progress.check();

    auto have = source.inventory();
    FileMap need;
    for (auto& [rel, size] : store.files) {
        auto it = have.find(rel);
        if (it == have.end() || (it->second < size && isCompressed(joinPath(source.winsxs(), rel)))) need.emplace(rel, size);
    }
    log(std::to_wstring(store.files.size()) + L" files in image, " + std::to_wstring(need.size()) + L" to check in");

    MoveResult r;
    if (!need.empty()) r = bringIn(wim, image.index, need, have, source, progress);
    faultPoint(L"moved");
    recordLoad(build, image.edition, r, 0, shownAs, id, {store.components.begin(), store.components.end()}, source, progress);
}

}

// Merges every Pro and Enterprise image in the file
void addImage(const std::wstring& image, const std::wstring& shownAs, RepairSource& source, Progress& progress) {
    source.requireReady();
    Wim wim(image, progress);
    for (auto& i : wantedImages(wim, shownAs)) {
        if (!source.history().isLoaded(wim.guid() + L"/" + std::to_wstring(i.index), std::to_wstring(i.build) + L"." + std::to_wstring(i.spBuild))) requireUpdated(i);
        loadOne(wim, i, shownAs, source, progress);
    }
}

void addEdition(Wim& wim, int index, const std::wstring& shownAs, RepairSource& source, Progress& progress) {
    source.requireReady();
    for (auto& i : wim.images()) if (i.index == index) return loadOne(wim, i, shownAs, source, progress);
    throw Error("There is no image " + std::to_string(index) + " in " + utf8(shownAs));
}

bool fewOriginals(const Originals& o) { return o.updated >= 100 && o.lost * 4 >= o.updated; }

StoreInfo storeOf(const Wim& wim, int index) {
    const auto store = readStore(wim, index);
    checkFamily(store.family, 0);
    StoreInfo info;
    std::vector<std::string> lines;
    struct Kept { bool plain = false, back = false; };     // back: r\, the way back to the first release. f\ leads the other way
    std::unordered_map<std::wstring, Kept, NoCaseHash, NoCaseEqual> folders;
    for (auto& [path, size] : store.files) {
        info.bytes += size;
        auto name = path;
        std::ranges::transform(name, name.begin(), towlower);
        lines.push_back(utf8(name) + "|" + std::to_string(size) + "\n");
        const auto cut = path.find(L'\\');
        if (cut == path.npos) continue;
        auto& k = folders[path.substr(0, cut)];
        const auto next = path.substr(cut + 1, 2);
        if (same(next, L"r\\")) k.back = true;
        else if (!same(next, L"f\\")) k.plain = true;
    }
    std::ranges::sort(lines);
    std::vector<uint8_t> all;
    for (auto& l : lines) all.insert(all.end(), l.begin(), l.end());
    info.mark = sha256(all);

    struct Newest { Version version; const Kept* kept = nullptr; size_t versions = 0; };
    std::unordered_map<std::wstring, Newest> components;
    for (auto& [name, kept] : folders) {
        const auto c = parseComponent(name);
        if (!c) continue;
        auto& n = components[knownKey(name)];
        n.versions++;
        if (!n.kept || n.version < c->version) n.version = c->version, n.kept = &kept;
    }
    for (auto& [key, n] : components) if (n.version.v[3] > 1 && n.kept->plain) {
        info.originals.updated++;
        if (n.versions == 1 && !n.kept->back) info.originals.lost++;
    }
    return info;
}

ImageInfo lookAtImage(const std::wstring& file, uint32_t family, Progress& progress) {
    std::optional<MountedIso> iso;
    if (same(std::filesystem::path(file).extension().wstring(), L".iso")) iso.emplace(file);
    Wim wim(iso ? iso->installImage() : file, progress);
    ImageInfo info{0, wantedImages(wim, file)};
    for (auto& i : info.images) {
        progress.check();
        requireUpdated(i);
        info.family = readStore(wim, i.index).family;
        checkFamily(info.family, family);
        family = info.family;                             // all images of one file go into one source
    }
    return info;
}

}
