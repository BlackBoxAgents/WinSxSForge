#include "diagnose.h"
#include "components.h"
#include "wim.h"
#include "wimbuild.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <unordered_set>

namespace forge {

namespace {

std::wstring lowerOf(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

bool isCompChar(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c == L'.';
}

std::wstring decodeLog(std::string_view raw) {
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        // UTF-16LE with BOM (Windows DISM/CBS logs can be UTF-16LE)
        std::wstring out;
        out.reserve((raw.size() - 2) / 2);
        for (size_t i = 2; i + 1 < raw.size(); i += 2)
            out.push_back((wchar_t)((unsigned char)raw[i] | ((unsigned char)raw[i + 1] << 8)));
        return out;
    }
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF)
        raw.remove_prefix(3);
    return wide(raw);
}

bool isFailureLine(const std::wstring& lowLine) {
    if (lowLine.find(L"(fixed)") != lowLine.npos) return false;                // DISM has repaired it
    return std::ranges::any_of(std::initializer_list<const wchar_t*>{L"cannot repair", L"corrupt", L"missing", L"not found", L"0x800f", L"failed"}, [&](auto* word) { return lowLine.find(word) != lowLine.npos; });
}

std::wstring memberFileOn(const std::wstring& line) {
    // CBS format: "Cannot repair member file [l:11]'charmap.exe' of ..." or "[l:...]\"foo.dll\""
    for (const wchar_t* tag : {L"]'", L"]\""}) {
        const auto at = line.find(tag);
        if (at == line.npos) continue;
        const wchar_t quote = tag[1];
        const auto end = line.find(quote, at + 2);
        if (end != line.npos && end > at + 2 && end - (at + 2) < 260) {
            const auto name = line.substr(at + 2, end - at - 2);
            if (isSafeRelative(name)) return name;
        }
    }
    return L"";
}

// "<component>\\wbemcore.dll": the summary of DISM names the file like this. A blank ends it only after a dot
std::wstring fileAfter(const std::wstring& line, size_t at) {
    if (at >= line.size() || line[at] != L'\\') return L"";
    std::wstring name;
    for (at++; at < line.size() && !wcschr(L"\t\r\"',", line[at]) && !(line[at] == L' ' && name.find(L'.', name.rfind(L'\\') + 1) != name.npos); at++) name += line[at];
    while (!name.empty() && name.back() == L' ') name.pop_back();
    return isSafeRelative(name) ? name : L"";
}

void scanComponentsIn(const std::wstring& line, std::set<std::pair<std::wstring, std::wstring>>& seen, std::vector<LogFinding>& out) {
    static const wchar_t* prefixes[] = {L"amd64_", L"wow64_", L"x86_", L"arm64_"};
    const auto low = lowerOf(line);
    const auto named = memberFileOn(line);
    for (auto* pfx : prefixes) {
        const size_t pLen = wcslen(pfx);
        for (size_t pos = 0; (pos = low.find(pfx, pos)) != low.npos; pos += pLen) {
            if (pos > 0 && isCompChar(line[pos - 1])) continue;
            size_t end = pos + pLen;
            while (end < line.size() && isCompChar(line[end])) end++;
            auto candidate = line.substr(pos, end - pos);
            if (candidate.ends_with(L".manifest")) candidate.resize(candidate.size() - 9);
            if (!parseComponent(candidate)) continue;
            const auto member = named.empty() ? fileAfter(line, end) : named;
            const auto key = std::pair{lowerOf(candidate), lowerOf(member)};
            if (seen.insert(key).second) {
                const auto lowCand = lowerOf(candidate);
                const bool nf3 = lowCand.find(L"netfx3") != lowCand.npos || lowCand.find(L"netfx35") != lowCand.npos;
                out.push_back({candidate, member, false, nf3});
            }
        }
    }
}

}

LogCheck parseRepairLog(std::string_view raw) {
    const auto text = decodeLog(raw);
    LogCheck result;
    std::set<std::pair<std::wstring, std::wstring>> seen;
    bool sfc = false, e081f = false, e0915 = false, e0906 = false, eScratch = false, ePending = false;
    for (size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find(L'\n', at), text.size());
        auto line = text.substr(at, end - at);
        at = end + 1;
        const auto low = lowerOf(line);
        if (low.find(L"0x800f081f") != low.npos || low.find(L"cbs_e_source_missing") != low.npos) e081f = true;
        if (low.find(L"0x800f0915") != low.npos || low.find(L"cbs_e_repair_failed") != low.npos) e0915 = true;
        if (low.find(L"0x800f0906") != low.npos || low.find(L"0x800f0954") != low.npos) e0906 = true;
        if (low.find(L"0x80070070") != low.npos || low.find(L"error_disk_full") != low.npos || low.find(L"not enough space") != low.npos) eScratch = true;
        if (low.find(L"0x800f0806") != low.npos) ePending = true;
        const auto before = result.components.size();
        if (isFailureLine(low)) scanComponentsIn(line, seen, result.components);
        if (low.find(L"cannot repair member file") != low.npos && result.components.size() == before) sfc = true;
    }
    if (sfc && result.components.empty()) result.hints.push_back(L"sfc could not repair some files, but does not say in which component they are. Run DISM /RestoreHealth on that PC and check the log again.");
    if (e081f) result.hints.push_back(L"0x800f081f: DISM did not find one or more files in the source it was given.");
    if (e0915) result.hints.push_back(L"0x800f0915: The repair content could not be found anywhere (local or WIM).");
    if (e0906) result.hints.push_back(L"0x800f0906 / 0x800f0954: Windows Update / WSUS was blocked or unreachable.");
    if (eScratch) result.hints.push_back(L"0x80070070 (disk/scratch full): In WinPE, pass /ScratchDir on a drive with free space.");
    if (ePending) result.hints.push_back(L"0x800f0806: Windows has unfinished changes. Restart the PC before DISM /RestoreHealth.");
    return result;
}

LogCheck checkRepairLog(const std::wstring& wimPath, const std::wstring& logPath, Progress& progress) {
    progress.check();
    std::ifstream file(logPath, std::ios::binary);        // unlike readFile: Windows may be writing it
    if (!file) throw Error("Cannot open " + utf8(logPath));
    const std::string raw{std::istreambuf_iterator<char>(file), {}};
    auto check = parseRepairLog(raw);
    progress.check();
    Wim wim(wimPath, progress);
    if (wim.images().size() == 1 && wim.name(1) == kRepairImage) check.wimInfo = wim.description(1);
    std::unordered_set<std::wstring, NoCaseHash, NoCaseEqual> entries;
    const std::wstring kStore = L"\\Windows\\WinSxS\\";
    for (auto& e : wim.list(1, L"\\Windows\\WinSxS")) {
        progress.check();
        if (e.path.size() > kStore.size()) entries.insert(e.path.substr(kStore.size()));
    }
    for (auto& f : check.components) {
        if (!f.file.empty()) f.inWim = entries.contains(joinPath(f.component, f.file));
        else f.inWim = entries.contains(f.component) || entries.contains(L"Manifests\\" + f.component + L".manifest");
    }
    const bool missingNf3 = std::ranges::any_of(check.components, [](auto& f) { return !f.inWim && f.netfx3; });
    if (missingNf3) check.hints.push_back(L"Missing .NET Framework 3.5 component(s): add ISO .NET 3.5 (sources\\sxs) on Updates and rebuild the WIM.");
    return check;
}

std::wstring formatLogCheck(const LogCheck& c) {
    std::wstring out;
    if (!c.wimInfo.empty()) out += c.wimInfo + L"\n\n";
    size_t covered = 0, missing = 0;
    for (auto& f : c.components) (f.inWim ? covered : missing)++;
    if (c.components.empty()) out += L"This log names no damaged or missing component.\n";
    else out += L"Damaged or missing in this log: " + std::to_wstring(c.components.size()) + L". Of these, " + std::to_wstring(covered) + L" in this WIM, " + std::to_wstring(missing) + L" not.\n";
    if (!c.hints.empty()) {
        out += L"\nNotes:\n";
        for (auto& h : c.hints) out += L"  - " + h + L"\n";
    }
    if (missing) {
        out += L"\nNot in this WIM:\n";
        for (auto& f : c.components) if (!f.inWim) out += L"  - " + f.component + (f.file.empty() ? L"" : L"  (" + f.file + L")") + (f.netfx3 ? L"  [.NET 3.5]" : L"") + L"\n";
    }
    if (covered) {
        out += L"\nIn this WIM:\n";
        for (auto& f : c.components) if (f.inWim) out += L"  + " + f.component + (f.file.empty() ? L"" : L"  (" + f.file + L")") + L"\n";
    }
    if (!out.empty() && out.back() == L'\n') out.pop_back();
    return out;
}

}
