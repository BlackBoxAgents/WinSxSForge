#include "download.h"
#include "source.h"
#include <windows.h>
#include <bits.h>
#include <winhttp.h>
#include <wrl/client.h>
#include <algorithm>
#include <filesystem>
#include <thread>

namespace forge {

using Microsoft::WRL::ComPtr;

namespace {

bool endsWith(const std::wstring& s, std::wstring_view tail) { return s.size() > tail.size() && s.ends_with(tail); }

std::string hresultText(HRESULT hr) {
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, (DWORD)hr, 0, (LPWSTR)&text, 0, nullptr);
    std::wstring s = text ? text : L"";
    LocalFree(text);
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    char code[16];
    snprintf(code, sizeof code, "0x%08X", (unsigned)hr);
    return utf8(s) + " (" + code + ")";
}

void need(HRESULT hr, const char* what) { if (FAILED(hr)) throw Error(std::string("BITS: ") + what + ": " + hresultText(hr)); }

std::wstring take(LPWSTR s) { std::wstring r = s ? s : L""; CoTaskMemFree(s); return r; }

struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);   // RPC_E_CHANGED_MODE: the caller's apartment is fine too
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

ComPtr<IBackgroundCopyJob> findJob(IBackgroundCopyManager& mgr, const std::wstring& name) {
    ComPtr<IEnumBackgroundCopyJobs> jobs;
    need(mgr.EnumJobs(0, &jobs), "listing jobs");
    ComPtr<IBackgroundCopyJob> job;
    ULONG n = 0;
    while (jobs->Next(1, &job, &n) == S_OK && n) {
        LPWSTR display = nullptr;
        if (SUCCEEDED(job->GetDisplayName(&display)) && take(display) == name) return job;
        job.Reset();
    }
    return {};
}

bool jobIsFor(IBackgroundCopyJob& job, const std::wstring& url, const std::wstring& target) {
    ComPtr<IEnumBackgroundCopyFiles> files;
    ComPtr<IBackgroundCopyFile> file;
    ULONG n = 0;
    if (FAILED(job.EnumFiles(&files)) || files->Next(1, &file, &n) != S_OK || !n) return false;
    LPWSTR remote = nullptr, local = nullptr;
    bool ok = SUCCEEDED(file->GetRemoteName(&remote)) && SUCCEEDED(file->GetLocalName(&local));
    std::wstring r = take(remote), l = take(local);
    return ok && isSameTransfer(r, l, url, target);
}

std::string jobError(IBackgroundCopyJob& job) {
    ComPtr<IBackgroundCopyError> err;
    if (FAILED(job.GetError(&err))) return "unknown error";
    LPWSTR text = nullptr;
    HRESULT code = S_OK;
    BG_ERROR_CONTEXT ctx;
    err->GetError(&ctx, &code);
    if (SUCCEEDED(err->GetErrorDescription(GetUserDefaultUILanguage(), &text))) { auto s = utf8(take(text)); while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back(); return s; }
    return hresultText(code);
}

}

std::wstring checkedUrl(std::wstring_view url) {
    std::wstring s(url);
    URL_COMPONENTS c{sizeof c};
    c.dwSchemeLength = c.dwHostNameLength = c.dwUserNameLength = c.dwPasswordLength = c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD)-1;
    if (s.empty() || !WinHttpCrackUrl(s.c_str(), (DWORD)s.size(), 0, &c) ||
        (c.nScheme != INTERNET_SCHEME_HTTP && c.nScheme != INTERNET_SCHEME_HTTPS) ||
        c.dwUserNameLength || c.dwPasswordLength || c.nPort != (c.nScheme == INTERNET_SCHEME_HTTPS ? 443 : 80))
        throw Error("The download link is not a plain web link: " + utf8(s));
    std::wstring host(c.lpszHostName, c.dwHostNameLength);
    for (auto& ch : host) ch = (wchar_t)towlower(ch);
    bool plain = std::ranges::all_of(host, [](wchar_t ch) { return (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-'; });
    if (!plain || !(endsWith(host, L".delivery.mp.microsoft.com") || endsWith(host, L".download.windowsupdate.com")))
        throw Error("The download link points to a host that is not Microsoft's: " + utf8(host));
    // Rebuilt from the parsed parts, so what BITS reads is what was checked
    return L"https://" + host + std::wstring(c.lpszUrlPath, c.dwUrlPathLength) + std::wstring(c.lpszExtraInfo, c.dwExtraInfoLength);
}

bool hasRightHash(const std::wstring& path, const CatalogFile& f, Progress& progress) {
    if (!f.sha256.empty()) return sha256File(path, &progress) == f.sha256;
    if (!f.sha1.empty()) return sha1File(path, &progress) == f.sha1;
    throw Error("The catalog gives no checksum for " + utf8(f.name) + ", so it cannot be trusted.");
}

bool isSameTransfer(const std::wstring& jobUrl, const std::wstring& jobTarget, const std::wstring& url, const std::wstring& target) {
    return jobUrl == url && CompareStringOrdinal(jobTarget.c_str(), -1, target.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool existingFileIsGood(const std::wstring& target, const CatalogFile& f, Progress& progress) {
    if (!present(target)) return false;
    if (hasRightHash(target, f, progress)) return true;
    if (progress.log) progress.log(L"The file " + target + L" is damaged and will be downloaded again.");
    std::error_code ec;                                   // its number only: its text is not UTF-8
    std::filesystem::remove(longPath(target), ec);
    if (ec) throw Error(errorText("Cannot delete the damaged file", target, ec.value()));
    return false;
}

std::wstring download(const CatalogFile& f, const std::wstring& dir, Progress& progress) {
    if (f.name.empty() || f.name.find_first_of(L"\\/:") != f.name.npos || f.name == L"..") throw Error("Unsafe file name: " + utf8(f.name));
    if (f.sha256.empty() && f.sha1.empty()) throw Error("The catalog gives no checksum for " + utf8(f.name) + ", so it will not be downloaded.");
    std::wstring url = checkedUrl(f.url), target = (std::filesystem::path(dir) / f.name).wstring();
    if (existingFileIsGood(target, f, progress)) return target;
    makeDirs(dir);

    ComScope com;
    ComPtr<IBackgroundCopyManager> mgr;
    need(CoCreateInstance(__uuidof(BackgroundCopyManager), nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&mgr)), "BITS is not available");
    std::wstring name = L"WinSxSForge " + f.name;
    auto job = findJob(*mgr.Get(), name);
    BG_JOB_STATE state{};
    // a failed job cannot be resumed, and one for another link or folder would put the file in the wrong place
    if (job && (!jobIsFor(*job.Get(), url, target) || (SUCCEEDED(job->GetState(&state)) &&
            (state == BG_JOB_STATE_ERROR || state == BG_JOB_STATE_CANCELLED || state == BG_JOB_STATE_ACKNOWLEDGED)))) {
        job->Cancel();
        job.Reset();
    }
    if (job) { if (progress.log) progress.log(L"Resuming the earlier download of " + f.name); }
    else {
        GUID id;
        need(mgr->CreateJob(name.c_str(), BG_JOB_TYPE_DOWNLOAD, &id, &job), "creating the job");
        // BITS wants a plain path, not a long-path prefix
        need(job->AddFile(url.c_str(), target.c_str()), "adding the file");
        need(job->SetPriority(BG_JOB_PRIORITY_FOREGROUND), "setting the priority");
    }
    // Also of an earlier job, which has the proxy of its time
    const std::wstring by = proxy();
    need(job->SetProxySettings(by.empty() ? BG_JOB_PROXY_USAGE_PRECONFIG : BG_JOB_PROXY_USAGE_OVERRIDE, by.empty() ? nullptr : by.c_str(), nullptr), "setting the proxy");
    need(job->Resume(), "starting the job");

    for (;;) {
        if (progress.cancel) { job->Suspend(); throw Cancelled{}; }   // the job lives on and resumes next time
        BG_JOB_PROGRESS p{};
        job->GetProgress(&p);
        need(job->GetState(&state), "reading the job state");
        if (progress.step) progress.step(state == BG_JOB_STATE_TRANSIENT_ERROR ? kTryingAgain : f.name, p.BytesTransferred, p.BytesTotal == BG_SIZE_UNKNOWN ? 0 : p.BytesTotal);
        if (state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ACKNOWLEDGED) break;               // the latter: another window has finished the same job
        if (state == BG_JOB_STATE_CANCELLED) throw Error("The download of " + utf8(f.name) + " was cancelled outside this program.");
        if (state == BG_JOB_STATE_ERROR) {
            std::string why = jobError(*job.Get());
            job->Cancel();
            throw Error("Download of " + utf8(f.name) + " failed: " + why);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    if (state == BG_JOB_STATE_TRANSFERRED) need(job->Complete(), "finishing the job");

    if (!hasRightHash(target, f, progress)) {
        const std::string wrong = "The downloaded " + utf8(f.name) + " does not match its checksum";
        std::error_code ec;
        std::filesystem::remove(longPath(target), ec);
        if (ec) throw Error(wrong + ". " + errorText("Cannot delete", target, ec.value()));
        throw Error(wrong + " and was deleted.");
    }
    return target;
}

}
