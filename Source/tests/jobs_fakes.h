// Small sources, images and patches, and a Start on them without a window
#pragma once
#include "fakes.h"
#include "jobs.h"
#include "startover.h"
#include <memory>
#include <utility>
using namespace forge;
namespace fs = std::filesystem;

inline std::wstring comp(const std::wstring& name, uint32_t n) { return L"amd64_" + name + L"_31bf3856ad364e35_10.0.26100." + std::to_wstring(n) + L"_none_0123456789abcdef"; }
inline std::wstring image(uint32_t n) {
    Files files;
    for (auto name : {L"microsoft-windows-ntdll", L"a"}) {
        files[comp(name, n) + L"\\" + name + L".dll"] = std::to_string(n);
        files[L"Manifests\\" + comp(name, n) + L".manifest"] = "<assembly />";
    }
    auto dir = std::wstring(L"jobs_image_") + std::to_wstring(n);
    return makeWim(freshDir(dir.c_str()), L"26200", std::to_wstring(n).c_str(), files);
}
inline const std::wstring& image2000() { static auto f = image(2000); return f; }
inline const std::wstring& image3000() { static auto f = image(3000); return f; }
inline const std::wstring& image4000() { static auto f = image(4000); return f; }
inline const std::wstring& image5000() { static auto f = image(5000); return f; }
inline const std::wstring& patch() {
    static auto f = [] {
        auto net = utf8(comp(L"net", 300));
        return makeCab(freshDir(L"jobs_patch"), {{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_DotNetRollup\" version=\"10.0.9999.1\" processorArchitecture=\"amd64\" language=\"neutral\" />"
            "<package identifier=\"KB300\" releaseType=\"Update\"></package></assembly>"}, {net + ".manifest", "<assembly><file name=\"net.dll\" /></assembly>"}, {net + "\\net.dll", "net"}});
    }();
    return f;
}
inline const std::wstring& twoParts() {                   // an update of two components
    static auto f = [] {
        std::vector<std::pair<std::string, std::string>> files{{"update.mum", "<?xml version=\"1.0\"?><assembly><assemblyIdentity name=\"Package_for_DotNetRollup\" version=\"10.0.9999.2\" processorArchitecture=\"amd64\" language=\"neutral\" />"
            "<package identifier=\"KB301\" releaseType=\"Update\"></package></assembly>"}};
        for (auto name : {L"net", L"other"}) {
            auto c = utf8(comp(name, 300));
            files.push_back({c + ".manifest", "<assembly><file name=\"x.dll\" /></assembly>"}), files.push_back({c + "\\x.dll", "x"});
        }
        return makeCab(freshDir(L"jobs_two"), files);
    }();
    return f;
}
inline bool there(const std::wstring& path) { return fs::exists(path); }
inline bool has(const std::wstring& text, const char* part) { return ::has(utf8(text), part); }
inline bool hasNot(const std::wstring& text, const wchar_t* part) { if (text.find(part) == text.npos) return true; printf("  got: %s\n", utf8(text).c_str()); return false; }

struct Job {
    std::wstring root;
    Progress p;
    std::wstring log, warned;
    std::vector<Question> asked;
    std::vector<bool> answers;                            // the last one for all further questions
    Order o;
    explicit Job(const wchar_t* name, std::vector<std::wstring> images = {}) : root(freshDir(name)) {
        p.log = [this](const std::wstring& m) { log += m + L"\n"; };
        p.warn = [this](const std::wstring& m) { warned += m + L"\n"; };
        o.folder = root;
        if (images.empty()) { o.empty = true; o.mode = Mode::StartOver; return; }
        RepairSource s(root, p);
        loadFiles(images, s, p);
    }
    Result run() {
        return runStart(o, p, [&](const Question& q) { asked.push_back(q); return answers.empty() ? false : answers[std::min(asked.size(), answers.size()) - 1]; });
    }
    Opened open() { return openFolder(root, p, [](auto&) {}); }
    std::vector<std::wstring> builds() const {
        std::vector<std::wstring> b;
        for (auto& r : History(root).rows()) b.push_back(r.build);
        return b;
    }
    FileMap files() const { return filesUnder(root); }
};
using Builds = std::vector<std::wstring>;
struct Held {                                             // a file that a PC or another program has open
    HANDLE h;
    explicit Held(const std::wstring& file, DWORD share = FILE_SHARE_READ) : h(CreateFileW(file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr)) { if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open"); }
    ~Held() { CloseHandle(h); }
};
struct QuickRetry { std::chrono::milliseconds old = History::retryFor; QuickRetry() { History::retryFor = std::chrono::milliseconds(200); } ~QuickRetry() { History::retryFor = old; } };
