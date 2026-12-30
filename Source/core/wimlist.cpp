#include "wimlist.h"
#include <windows.h>

namespace forge {

namespace {

const std::string kFirst = "\xEF\xBB\xBF" "List of patches in a repair WIM, written by WinSxSForge", kId = "\r\nWIM ID:   ";

}

std::optional<WimList> listFrom(const std::wstring& d) {
    const std::wstring image = L"Image: ", edition = L". Edition: ", build = L". Build: ", updates = L". Updates: ", left = L". Files left out: ", made = L". Made by ";
    // From the end: the name of the image can be anything
    const auto m = d.rfind(made), u = d.rfind(updates, m), b = d.rfind(build, u), e = d.rfind(edition, b);
    if (!d.starts_with(image) || !d.ends_with(L'.') || m == d.npos || u == d.npos || b == d.npos || e == d.npos || !(e < b && b < u && u < m)) return {};
    auto between = [&](size_t from, const std::wstring& key, size_t to) { from += key.size(); return d.substr(from, to - from); };
    WimList l;
    l.later = true;
    l.image = between(0, image, e), l.edition = between(e, edition, b), l.build = between(b, build, u), l.program = between(m, made, d.size() - 1);
    const auto f = d.find(left, u), end = std::min(f, m);
    if (f < m) l.left.push_back(between(f, left, m) + L" files, because older versions that they build on are not in this image");
    if (const auto all = between(u, updates, end); all != L"none") for (size_t at = 0, next; at < all.size(); at = next + 2) {
        next = std::min(all.find(L", ", at), all.size());
        l.updates.push_back(all.substr(at, next - at));
    }
    return l;
}

std::string listText(const WimList& l, const std::wstring& wim) {
    std::wstring text = L"\n\nWIM:      " + wim.substr(wim.rfind(L'\\') + 1) + L"\nWIM ID:   " + l.id + (l.sha256.empty() ? L"" : L"\nSHA-256:  " + l.sha256) + L"\nImage:    " + l.image + L"\nEdition:  " + l.edition + L"\nBuild:    " + l.build + L"\nMade:     " + l.made + L"\nMade by:  " + l.program;
    auto lines = [&](const wchar_t* head, const std::vector<std::wstring>& all, const wchar_t* none) {
        text += std::wstring(L"\n\n") + head + L"\n";
        if (all.empty()) text += std::wstring(L"  ") + none + L"\n";
        for (size_t i = 0; i < all.size(); i++) text += L"  " + std::to_wstring(i + 1) + L". " + all[i] + L"\n";
        text.pop_back();
    };
    lines(L"Updates, in the order in which they were added:", l.updates, L"None");
    lines(L"Left out:", l.left, L"Nothing");
    if (l.later) text += L"\n\nThis list was made from what the WIM says of itself, so the updates have no titles here.";
    text += L"\n\nDo not write into this file: the program replaces it when it makes or copies a WIM of this name.\n";
    std::string out = kFirst;
    for (char c : utf8(text)) out += c == '\n' ? "\r\n" : std::string(1, c);
    return out;
}

std::wstring groupLeftOut(const std::vector<std::wstring>& components) {
    if (components.empty()) return L"";
    size_t core = 0, iis = 0, dotnet = 0, drivers = 0, other = 0;
    auto hasWord = [](const std::wstring& s, const wchar_t* w) { return s.find(w) != s.npos; };
    for (auto raw : components) {
        for (auto& c : raw) c = (wchar_t)towlower(c);
        if (hasWord(raw, L"-iis-") || hasWord(raw, L"microsoft-windows-iis") || hasWord(raw, L"w3svc")) iis++;
        else if (hasWord(raw, L"netfx") || hasWord(raw, L"dotnet") || hasWord(raw, L"aspnet") || hasWord(raw, L"-clr-")) dotnet++;
        else if (hasWord(raw, L"_dual_") || hasWord(raw, L".inf_") || hasWord(raw, L"-driver") || hasWord(raw, L"-prn")) drivers++;
        else if (hasWord(raw, L"ntdll") || hasWord(raw, L"kernel") || hasWord(raw, L"ntoskrnl") || hasWord(raw, L"shell32") || hasWord(raw, L"explorer") || hasWord(raw, L"win32k") || hasWord(raw, L"advapi32") || hasWord(raw, L"user32") || hasWord(raw, L"combase") || hasWord(raw, L"rpcrt4") || hasWord(raw, L"crypt32") || hasWord(raw, L"sechost") || hasWord(raw, L"lsass") || hasWord(raw, L"servicingstack") || hasWord(raw, L"windows-os-")) core++;
        else other++;
    }
    std::wstring out = std::to_wstring(core) + L" Core OS";
    if (iis) out += L", " + std::to_wstring(iis) + L" IIS";
    if (dotnet) out += L", " + std::to_wstring(dotnet) + L" .NET";
    if (drivers) out += L", " + std::to_wstring(drivers) + L" Drivers";
    if (other) out += L", " + std::to_wstring(other) + L" Other";
    return out;
}

std::wstring listPath(const std::wstring& wim) { return wim.substr(0, wim.rfind(L'.')) + L".txt"; }

std::optional<std::wstring> listedWim(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!present(file) || !GetFileAttributesExW(longPath(file).c_str(), GetFileExInfoStandard, &a)) return {};
    if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || a.nFileSizeHigh || a.nFileSizeLow > 4 << 20) return {};     // no list is that long
    const auto data = readFile(file);
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    if (!text.starts_with(kFirst)) return {};
    const auto at = text.find(kId);
    return at == text.npos ? L"" : wide(text.substr(at + kId.size(), text.find("\r\n", at + 2) - at - kId.size()));
}

void writeList(const std::wstring& file, const std::string& text) {
    const bool there = present(file);
    if (there && !listedWim(file)) throw Error(utf8(file) + " was not written by this program, so it stays as it is.");
    const auto temp = file + kPart;
    try {
        writeFlushed(temp, text);
        if (DWORD error = moveFile(temp, file, MOVEFILE_WRITE_THROUGH | (there ? MOVEFILE_REPLACE_EXISTING : 0))) throw Error(errorText("Cannot write", file, error));
    }
    catch (...) { DeleteFileW(longPath(temp).c_str()); throw; }
}

}
