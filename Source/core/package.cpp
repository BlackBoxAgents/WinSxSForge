// What is inside an MSU or CAB: a port of the script's Get-MsuParts, Expand-Package, New-Package and Get-Pieces.
// None of it is ours: every name is checked before it becomes part of a path, every number before it is used.
#include "package.h"
#include "cab.h"
#include "components.h"
#include "loader.h"
#include "wim.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <climits>
#include <filesystem>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace forge {

namespace {

constexpr int kMaxDepth = 4;                              // real updates nest two levels

bool same(const std::wstring& a, const wchar_t* b) { return NoCaseEqual()(a, b); }
bool starts(const std::wstring& s, const wchar_t* with) { return same(s.substr(0, wcslen(with)), with); }
bool ends(const std::wstring& s, const wchar_t* with) { return s.size() >= wcslen(with) && same(s.substr(s.size() - wcslen(with)), with); }
bool isTop(const std::wstring& path) { return path.find(L'\\') == path.npos; }
bool holds(const std::vector<std::wstring>& names, const std::wstring& name) { return std::ranges::any_of(names, [&](auto& n) { return same(n, name.c_str()); }); }

std::vector<std::wstring> topFiles(const Wim& wim) {
    std::vector<std::wstring> names;
    for (auto& e : wim.list(1, L"\\")) if (!e.directory && isTop(e.path.substr(1))) names.push_back(e.path.substr(1));
    return names;
}

// Big MSUs are WIM files inside, small ones are CABs. Only the parts worth reading, so not the AI model apps
std::vector<std::wstring> msuParts(const Wim& msu) {
    auto parts = topFiles(msu);
    std::erase_if(parts, [](auto& n) { return !(starts(n, L"Windows") && (ends(n, L".wim") || ends(n, L".psf"))) && !(starts(n, L"SSU-") && ends(n, L".cab")); });
    std::ranges::sort(parts);
    return parts;
}

std::string_view tagAt(std::string_view xml, size_t at) { return at == xml.npos ? std::string_view() : xml.substr(at, xml.find('>', at) - at); }

// Reads update.mum in dir. peek: the manifests, which tell the family of a .NET update, will not be looked at
Package describe(const std::wstring& dir, uint32_t family, bool peek) {
    auto bytes = readFile(joinPath(dir, L"update.mum"));
    std::string_view mum(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    Package p;
    p.mum = readMum(mum);
    auto &arch = p.mum.arch, &version = p.mum.version;
    auto mine = std::to_wstring(family);
    if (!same(arch, L"amd64")) throw Error("This update is for " + utf8(arch) + ", not x64.");
    size_t dot = version.find(L'.');
    auto first = version.substr(0, dot);
    if (first.size() == 5 && first.find_first_not_of(L"0123456789") == first.npos && family && first != mine) otherFamily(first, family);

    p.dir = dir;
    p.name = p.mum.name;
    p.build = first == mine && dot != version.npos ? version.substr(0, version.find(L'.', dot + 1)) : version;
    p.kb = p.mum.kb;
    auto nameHas = [&](const wchar_t* part) { return FindStringOrdinal(FIND_FROMSTART, p.name.c_str(), -1, part, -1, TRUE) >= 0; };
    p.needed = !nameHas(L"SafeOSDU") && !nameHas(L"SetupDU");
    // .NET updates: their components are 10.0.27000.x, so what counts is the Windows version in the list right below <parent>
    std::string other;
    size_t at = 0;
    while (!p.namesFamily && (at = mum.find("<parent", at)) != mum.npos)
        while (!p.namesFamily && (at = mum.find('>', at)) != mum.npos) {
            for (at++; at < mum.size() && isSpace(mum[at]);) at++;
            if (!mum.substr(at).starts_with("<assemblyIdentity ")) break;
            auto parent = attribute(tagAt(mum, at), "version");
            if (parent.size() <= 10 || !parent.starts_with("10.0.") || parent[10] != '.') continue;
            other = parent.substr(5, 5);
            p.namesFamily = familyOf(std::atoi(other.c_str())) == family;      // one for 26H2 can name its own build
        }
    if (peek && family && first != mine && !p.namesFamily && !other.empty()) otherFamily(wide(other), family);
    return p;
}

bool isForeign(const std::wstring& catalog) {
    // Simpler than the script's pattern: std::regex goes deeper for each round of a repeated group, and the name is not ours
    static const std::wregex otherLanguage(LR"(~(?!en-US~)[a-z]{2,3}-[\w-]+~)", std::regex::icase);
    return std::regex_search(catalog, otherLanguage);
}

// names: the files in the top folder of the package, others are passed over
void addNames(Package& p, const std::vector<std::wstring>& names) {
    for (auto& n : names) {
        if (!isTop(n)) continue;
        if (ends(n, L".manifest")) p.manifests.push_back(checkedPath(n).substr(0, n.size() - 9));
        else if (ends(n, L".cat") && !isForeign(n)) p.catalogs.push_back(checkedPath(n));
    }
}

// The list of files in an update, read tag by tag: whatever is not where it should be is a format this program does not know
class FileList {
public:
    explicit FileList(const std::wstring& file) : bytes_(readFile(file)), xml_(reinterpret_cast<const char*>(bytes_.data()), bytes_.size()) {}
    static void require(bool ok) { if (!ok) throw Error("The list of files in this update has a format this program does not know."); }

    std::optional<std::string_view> nextFile() {          // attributes of the next <File>; a list without any is refused
        while ((at_ = xml_.find("<File", at_)) != xml_.npos) {
            at_ += 5;
            if (at_ < xml_.size() && isalnum((unsigned char)xml_[at_])) continue;      // <Files>
            any_ = true;
            return next("");
        }
        require(any_);
        return std::nullopt;
    }
    bool sees(std::string_view tag) {
        while (at_ < xml_.size() && isSpace(xml_[at_])) at_++;
        return xml_.substr(std::min(at_, xml_.size())).starts_with(tag);
    }
    std::string_view next(std::string_view tag) {         // the next tag must be this one; returns its attributes
        bool here = sees(tag);
        size_t from = at_ + tag.size(), end = xml_.find('>', at_);
        require(here && end != xml_.npos && from <= end);
        at_ = end + 1;
        return xml_.substr(from, end - from);
    }
    std::string hash() {
        auto tag = next("<Hash ");
        auto value = attribute(tag, "value");
        require(attribute(tag, "alg") == "SHA256" && value.size() == 64 && value.find_first_not_of("0123456789ABCDEFabcdef") == value.npos);
        return value;
    }
    static bool isPacked(std::string_view source) {
        auto type = attribute(source, "type");
        require(type == "RAW" || type == "PA30");
        return type == "PA30";
    }

private:
    std::vector<uint8_t> bytes_;
    std::string_view xml_;
    size_t at_ = 0;
    bool any_ = false;
};

// Microsoft's CABs hold their files under numbers, many as a delta on another file of the same CAB. expand.exe undoes that, FDI does not.
const wchar_t* const kIndex = L"_manifest_.cix.xml";
// The monthly updates of Windows 10 are a CAB with a table of contents around the servicing stack and the update itself, whose files are in several CABs, named in a list
const wchar_t* const kContents = L"toc.xml";
const wchar_t* const kCabList = L"cabinet.cablist.ini";

// stored: where the CAB was unpacked, unpacked: the files in it. Puts them in dir under their own names and returns these.
// <File id name><Hash of the file/><Delta><Source type name><Hash of the stored file/></Source><Basis file="id of an earlier one"/></Delta></File>
std::vector<std::wstring> restoreFiles(const std::wstring& stored, const std::vector<std::wstring>& unpacked, const std::wstring& dir, const Progress& progress) {
    FileList list(joinPath(stored, kIndex));
    auto check = [](std::span<const uint8_t> data, const std::string& hash, const std::wstring& name) {
        if (_stricmp(sha256(data).c_str(), hash.c_str())) throw Error(utf8(name) + " does not match Microsoft's hash");
    };
    auto pathIn = [](std::string_view tag) {              // as extractCab treats the names in a CAB
        auto path = checkedPath(wide(attribute(tag, "name")));
        std::ranges::replace(path, L'/', L'\\');
        return path;
    };
    // Every stored file is used once and every target comes once: anything else would lose a file without a word
    std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual> unused(unpacked.begin(), unpacked.end()), targets;
    list.require(unused.size() == unpacked.size());
    unused.erase(kIndex);
    std::unordered_map<std::string, std::wstring> byId;
    std::vector<std::wstring> names;
    while (auto tag = list.nextFile()) {
        progress.check();
        auto name = pathIn(*tag);
        auto hash = list.hash();
        list.require(list.next("<Delta").empty());
        auto source = list.next("<Source ");
        bool packed = list.isPacked(source);
        auto from = pathIn(source);
        list.require(unused.erase(from) && targets.insert(name).second);
        auto data = readFile(joinPath(stored, from));
        check(data, list.hash(), name);
        list.next("</Source");
        std::vector<uint8_t> base;
        if (list.sees("<Basis ")) {
            auto it = byId.find(attribute(list.next("<Basis "), "file"));
            list.require(packed && it != byId.end());
            base = readFile(joinPath(dir, it->second));
        }
        list.next("</Delta");
        if (packed) {
            auto whole = applyDelta(base, data);
            if (!whole) throw Error(utf8(name) + " could not be unpacked");
            data = std::move(*whole);
        }
        check(data, hash, name);
        auto path = joinPath(dir, name);
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(longPath(path)).parent_path(), ec);
        if (ec) throw Error(errorText("Cannot create the folder of", path, ec.value()));
        try { writeFile(path, data); }
        catch (const Error&) {
            auto full = diskFullText(dir, ERROR_SUCCESS, data.size());
            if (full.empty()) throw;
            throw Error(full);
        }
        byId[attribute(*tag, "id")] = name;
        names.push_back(std::move(name));
    }
    list.require(unused.empty());
    return names;
}

class Opener {
public:
    std::vector<Package> packages;
    Opener(uint32_t family, bool peek, Progress& progress) : family_(family), peek_(peek), progress_(progress) {}

    void open(const std::wstring& file, const std::wstring& dir, int depth) {
        if (depth > kMaxDepth) throw Error("This update has too many CAB files inside each other.");
        auto type = firstBytes(file);
        if (type == "MSWI") openMsu(file, dir, depth);
        else if (type == "MSCF") openCab(file, dir, depth);
        else throw Error("Not an MSU or CAB file, or it is damaged.");
    }

private:
    uint32_t family_;
    bool peek_;
    Progress& progress_;

    void openMsu(const std::wstring& file, const std::wstring& dir, int depth) {
        Wim msu(file, progress_);
        auto parts = msuParts(msu);
        if (parts.empty()) throw Error("This MSU holds no Windows update this program knows.");
        auto psfOf = [](const std::wstring& wim) { return wim.substr(0, wim.size() - 4) + L".psf"; };
        bool monthly = false;
        for (auto& p : parts) {
            if (!ends(p, L".wim")) continue;
            monthly = true;
            if (!holds(parts, psfOf(p))) throw Error(utf8(p) + " has no .psf file with it");
        }
        if (peek_) std::erase_if(parts, [&](auto& p) { return ends(p, L".psf") || (monthly && ends(p, L".cab")); });
        if (parts.empty()) throw Error("This file holds no Windows update this program knows.");
        std::vector<std::wstring> paths;
        for (auto& p : parts) paths.push_back(L"\\" + checkedPath(p));
        msu.extract(1, paths, dir);
        int n = 0;
        for (auto& p : parts) if (ends(p, L".cab")) open(joinPath(dir, p), joinPath(dir, L"c" + std::to_wstring(++n)), depth + 1);
        for (auto& p : parts) {
            if (!ends(p, L".wim")) continue;
            auto inner = joinPath(dir, L"w" + std::to_wstring(++n));
            Wim wim(joinPath(dir, p), progress_);
            wim.extract(1, peek_ ? std::vector<std::wstring>{L"\\update.mum"} : std::vector<std::wstring>{L"\\update.mum", L"\\express.psf.cix.xml"}, inner);
            auto package = describe(inner, family_, peek_);
            if (peek_) { packages.push_back(std::move(package)); continue; }
            package.wim = joinPath(dir, p);
            package.psf = joinPath(dir, psfOf(p));
            addNames(package, topFiles(wim));             // unpacking every manifest takes minutes, so only list them here
            packages.push_back(std::move(package));
        }
    }

    // The files of all CABs on the list, put into dir. names: what is there already
    std::vector<std::wstring> filesOfCabs(const std::wstring& dir, const std::vector<std::wstring>& names) {
        auto bytes = readFile(joinPath(dir, kCabList));
        std::string_view list(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::vector<std::wstring> files;
        std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual> taken(names.begin(), names.end());
        for (size_t at = 0, end; at < list.size(); at = end + 1) {             // Cabinet1 = Cab_1_for_KB5143583.cab
            end = std::min(list.find('\n', at), list.size());
            auto line = list.substr(at, end - at);
            auto cut = line.find('=');
            if (cut == line.npos) continue;
            line.remove_prefix(cut + 1);
            while (!line.empty() && isSpace(line.front())) line.remove_prefix(1);
            while (!line.empty() && isSpace(line.back())) line.remove_suffix(1);
            const auto cab = wide(line);
            FileList::require(ends(cab, L".cab") && holds(names, cab));
            // Of 150,000 files, 45,000 are for packages and languages that nobody looks at
            for (auto& f : extractCab(joinPath(dir, cab), dir, [&](const std::wstring& n) {
                progress_.check();
                if (isTop(n) && (ends(n, L".mum") || (ends(n, L".cat") && (isForeign(n) || taken.contains(n))))) return false;       // update.cat can be here again
                FileList::require(taken.insert(n).second);
                return true;
            })) files.push_back(f);
            DeleteFileW(longPath(joinPath(dir, cab)).c_str());
        }
        FileList::require(!files.empty());
        return files;
    }

    void openCab(const std::wstring& file, const std::wstring& dir, int depth) {
        auto unpack = [&](const std::wstring& to, const std::function<bool(const std::wstring&)>& wanted) {
            return extractCab(file, to, [&](const std::wstring& name) { progress_.check(); return wanted(name); });
        };
        auto isMain = [](const std::wstring& n) { return same(n, L"update.mum") || same(n, kIndex) || same(n, kContents) || same(n, kCabList); };
        auto isPart = [](const std::wstring& n) { return isTop(n) && ends(n, L".cab") && !starts(n, L"WSUSSCAN") && !starts(n, L"DesktopDeployment"); };
        std::vector<std::wstring> names;
        if (peek_) names = unpack(dir, isMain);           // the CABs beside update.mum can be 1 GB
        auto isSigned = [](const std::wstring& n) { return isTop(n) && ends(n, L".cat") && !isForeign(n); };
        if (!holds(names, L"update.mum")) names = unpack(dir, [&](auto& n) { return isMain(n) || isPart(n) || isSigned(n); });
        const bool around = holds(names, kContents) && !peek_ && std::ranges::any_of(names, isPart);          // what counts is in the CABs, and its update.mum is there again
        if (holds(names, L"update.mum") && !around) {
            auto package = describe(dir, family_, peek_);
            if (package.needed && !peek_ && holds(names, kCabList)) {
                if (depth) DeleteFileW(longPath(file).c_str());                // unpacked by now, and as big as all that follows
                package.files = filesOfCabs(dir, names);
                addNames(package, package.files);
                addNames(package, names);                 // update.cat, beside update.mum
            }
            else if (package.needed && !peek_) {
                auto all = [](auto&) { return true; };
                if (holds(names, kIndex)) {
                    auto stored = joinPath(dir, L"_stored");
                    auto unpacked = unpack(stored, all);
                    package.files = restoreFiles(stored, unpacked, dir, progress_);
                }
                else {
                    package.files = unpack(dir, all);     // numbers without the index: it has a name this program does not know
                    FileList::require(std::ranges::none_of(package.files, [](auto& n) { return n.find_first_not_of(L"0123456789") == n.npos; }));
                }
                if (holds(package.files, L"express.psf.cix.xml"))
                    throw Error(utf8(std::filesystem::path(file).filename().wstring()) + " keeps its files in a separate .psf. Use the MSU instead.");
                addNames(package, package.files);
            }
            packages.push_back(std::move(package));
            return;
        }
        FileList::require(!holds(names, kIndex));         // its update.mum may be there under a number
        std::erase_if(names, [&](auto& n) { return !isPart(n); });
        std::ranges::sort(names);
        if (around && depth) DeleteFileW(longPath(file).c_str());
        int n = 0;
        for (auto& cab : names) open(joinPath(dir, cab), joinPath(dir, L"c" + std::to_wstring(++n)), depth + 1);
    }
};

// path: <component>\<file>, with n\ or f\ before the file if it is stored as a delta
Piece makePiece(const std::wstring& path) {
    size_t cut = path.find(L'\\');
    Piece p{path.substr(0, cut), path.substr(cut + 1), {}};
    if (p.path.size() > 2 && (starts(p.path, L"n\\") || starts(p.path, L"f\\"))) {
        p.job.kind = starts(p.path, L"n") ? Kind::NoBase : Kind::NeedsBase;
        p.path.erase(0, 2);
    }
    checkedPath(p.component);
    checkedPath(p.path);
    return p;
}

// express.psf.cix.xml: <File name="..."><Hash of the file/><Delta><Source type offset length><Hash of the stored piece/>...
std::vector<Piece> readPieceList(const std::wstring& file, const std::wstring& psf, const Progress& progress) {
    FileList list(file);
    auto number = [&](std::string_view tag, const char* name, auto& value) {
        auto text = attribute(tag, name);
        auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        list.require(error == std::errc() && end == text.data() + text.size());
    };
    std::vector<Piece> pieces;
    while (auto tag = list.nextFile()) {
        progress.check();
        auto name = wide(attribute(*tag, "name"));
        list.require(!name.empty());
        if (isTop(name)) continue;                        // not a file of a component: historycix.cab
        auto p = makePiece(name);
        p.job.source = psf;
        p.job.fileHash = list.hash();
        list.require(list.next("<Delta").empty());
        auto source = list.next("<Source ");
        p.job.unpack = list.isPacked(source);
        number(source, "offset", p.job.offset);
        number(source, "length", p.job.length);
        p.job.packedHash = list.hash();
        pieces.push_back(std::move(p));
    }
    return pieces;
}

}

Mum readMum(std::string_view xml) {
    auto id = tagAt(xml, findTag(xml, "<assemblyIdentity", 0));
    Mum m{wide(attribute(id, "name")), wide(attribute(id, "version")), wide(attribute(id, "processorArchitecture"))};
    for (size_t at = findTag(xml, "<package", 0); at != xml.npos && m.kb.empty(); at = findTag(xml, "<package", xml.find('>', at))) {
        m.kb = wide(attribute(tagAt(xml, at), "identifier"));
        m.type = wide(attribute(tagAt(xml, at), "releaseType"));
    }
    m.date = wide(attribute(tagAt(xml, findTag(xml, "<assembly", 0)), "creationTimeStamp")).substr(0, 10);
    return m;
}

std::vector<Package>::iterator mainOf(std::vector<Package>& packages) {
    auto main = std::ranges::find_if(packages, [](auto& p) { return !starts(p.name, L"Package_for_ServicingStack"); });
    return main == packages.end() ? packages.begin() : main;
}

const std::wstring& checkedPath(const std::wstring& path) {
    if (!isSafeRelative(path)) throw Error("This update holds a path that is not allowed: " + utf8(path));
    return path;
}

void otherFamily(const std::wstring& found, uint32_t family) {
    throw Error("This update is for " + utf8(found) + ", a different Windows family than 10.0." + std::to_string(family) + ". Use a separate repair source folder for it.");
}

Job wholeFile(const std::wstring& path) {
    std::error_code ec;
    auto size = std::filesystem::file_size(longPath(path), ec);
    if (ec) throw Error(errorText("Cannot read", path, ec.value()));
    if (size > UINT32_MAX) throw Error(utf8(path) + " is too big.");
    Job j;
    j.source = path;
    j.length = (uint32_t)size;
    return j;
}

std::vector<Package> openPackages(const std::wstring& file, const std::wstring& dir, uint32_t family, Progress& progress) {
    Opener opener(family, false, progress);
    opener.open(file, dir, 0);
    // The script takes this for "not needed" and never looks at the file again
    if (opener.packages.empty()) throw Error("This file holds no Windows update this program knows.");
    for (auto& p : opener.packages) if (p.needed && p.manifests.empty()) throw Error(utf8(p.name) + " holds no Windows update this program knows.");
    return std::move(opener.packages);
}

std::vector<Package> peekPackages(const std::wstring& file, const std::wstring& dir, uint32_t family, Progress& progress) {
    Opener opener(family, true, progress);
    opener.open(file, dir, 0);
    if (opener.packages.empty()) throw Error("This file holds no Windows update this program knows.");
    return std::move(opener.packages);
}

std::vector<Piece> piecesOf(const Package& package, const Progress& progress) {
    if (!package.psf.empty()) return readPieceList(joinPath(package.dir, L"express.psf.cix.xml"), package.psf, progress);
    std::vector<Piece> pieces;
    for (auto& f : package.files) {
        progress.check();
        if (isTop(f) || !parseComponent(f.substr(0, f.find(L'\\')))) continue;
        auto p = makePiece(f);
        auto kind = p.job.kind;
        p.job = wholeFile(joinPath(package.dir, f));
        p.job.kind = kind;
        pieces.push_back(std::move(p));
    }
    return pieces;
}

int loadOrder(const std::wstring& file) {
    if (!ends(file, L".msu") && !ends(file, L".cab")) return 0;
    try {
        if (firstBytes(file) == "MSWI") {
            Progress none;
            for (auto& part : msuParts(Wim(file, none))) {
                if (!starts(part, L"SSU-")) continue;     // SSU-26100.1742-x64.cab: 1742
                size_t dot = part.find_first_not_of(L"0123456789", 4);
                if (dot > 4 && dot < part.size() - 1 && part[dot] == L'.' && iswdigit(part[dot + 1])) return _wtoi(part.c_str() + dot + 1);       // INT_MAX if it does not fit
            }
        }
    }
    catch (const std::exception&) {}                      // a damaged file is reported when it is loaded
    return INT_MAX;
}

}
