#include "worker.h"
#include "diag.h"
#include <filesystem>

namespace forge {

namespace {

std::wstring stamp() {                                    // "2026-12-22 14:05:09"
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t text[32];
    swprintf(text, std::size(text), L"%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return text;
}

}

Worker::Worker(HWND window) : window_(window) {
    openLog();
    progress_.log = [this](const std::wstring& text) { log(text); };
    progress_.warn = [this](const std::wstring& text) {
        log(L"WARNING: " + text);
        std::lock_guard lock(mutex_);
        news_.warnings.push_back(forWindow(text));
    };
    // Called up to thousands of times a second: only kept here, until the window asks for it
    progress_.step = [this](const std::wstring& what, uint64_t done, uint64_t total) {
        std::lock_guard lock(mutex_);
        news_.what = what;
        news_.done = done;
        news_.total = total;
        news_.step = true;
        if (what != step_ && debugOn()) write(stamp() + L"  DEBUG step: " + (step_ = what));
    };
    progress_.debug = [this](const std::wstring& text) { debug(text); };
    thread_ = std::thread([this] { loop(); });
}

Worker::~Worker() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        waiting_.clear();
        progress_.cancel = true;
    }
    changed_.notify_all();
    thread_.join();
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
}

void Worker::openLog() {
    auto dir = settingsDir();
    if (dir.empty()) return;
    auto file = joinPath(dir, L"log.txt");
    std::error_code none;
    std::filesystem::create_directories(dir, none);
    if (auto size = std::filesystem::file_size(file, none); !none && size > 5 << 20) MoveFileExW(file.c_str(), joinPath(dir, L"log_old.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    file_ = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Worker::log(const std::wstring& text) {
    auto shown = forWindow(text);
    for (size_t at = 0; (at = shown.find(L"\r\n", at)) != std::wstring::npos;) shown.insert(at += 2, 10, L' ');            // under the text, not under the time
    auto now = stamp();
    std::lock_guard lock(mutex_);
    write(now + L"  " + shown);
    news_.lines.push_back(now.substr(11) + L"  " + shown + L"\r\n");                       // the window needs no date
    news_.what = std::move(shown);
    news_.step = false;
}

void Worker::write(const std::wstring& text) {
    auto bytes = utf8(text + L"\r\n");
    DWORD n = 0;
    if (file_ != INVALID_HANDLE_VALUE) WriteFile(file_, bytes.data(), (DWORD)bytes.size(), &n, nullptr);
}

void Worker::debug(const std::wstring& text) {
    if (!debugOn()) return;
    std::lock_guard lock(mutex_);
    write(stamp() + L"  DEBUG " + text);
}

Worker::News Worker::takeNews() {
    std::lock_guard lock(mutex_);
    News news = news_;
    news_.lines.clear();
    news_.warnings.clear();
    return news;
}

void Worker::post(std::function<void(Progress&)> work, Done done) {
    auto job = std::make_unique<Job>(std::move(work), std::move(done), nullptr);
    {
        std::lock_guard lock(mutex_);
        waiting_.push_back(std::move(job));
    }
    changed_.notify_all();
}

void Worker::cancel() {
    std::deque<std::unique_ptr<Job>> dropped;
    {
        std::lock_guard lock(mutex_);
        progress_.cancel = true;
        dropped.swap(waiting_);
    }
    changed_.notify_all();                                // it may wait for an answer
    for (auto& job : dropped) {
        job->error = std::make_exception_ptr(Cancelled{});
        if (send(kDone, job.get())) (void)job.release();
    }
}

void Worker::loop() {
    keepStackForCrash();
    for (;;) {
        std::unique_ptr<Job> job;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return stop_ || !waiting_.empty(); });
            if (stop_) return;
            job = std::move(waiting_.front());
            waiting_.pop_front();
            step_.clear();
            news_.step = false;                           // that was of the job before
            progress_.cancel = false;                     // under the lock: a Cancel from now on is for this job
        }
        const auto begun = GetTickCount64();
        debug(L"job begins");
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);           // the PC does not go to sleep meanwhile. The screen may
        try { job->work(progress_); }
        catch (...) { job->error = std::current_exception(); }
        SetThreadExecutionState(ES_CONTINUOUS);
        debug(L"job ended after " + std::to_wstring(GetTickCount64() - begun) + L" ms" + (job->error ? L", with an error or cancelled" : L""));
        if (send(kDone, job.get())) (void)job.release();
    }
}

bool Worker::send(UINT message, void* what) const {
    while (!PostMessageW(window_, message, 0, (LPARAM)what)) {
        if (!IsWindow(window_)) return false;
        Sleep(50);                                        // the queue is full; an answer that gets lost would leave the window busy for ever
    }
    return true;
}

void Worker::done(LPARAM p) {
    std::unique_ptr<Job> job((Job*)p);
    job->done(job->error);
}

void Worker::inWindow(std::function<void()> f) {
    auto kept = std::make_unique<std::function<void()>>(std::move(f));
    if (send(kCall, kept.get())) (void)kept.release();
}

void Worker::call(LPARAM p) {
    std::unique_ptr<std::function<void()>> f((std::function<void()>*)p);
    (*f)();
}

Answer Worker::ask(const Question& question) {
    auto asked = std::make_shared<Asked>(question);       // also of the window, which may answer when this has long ended
    auto message = std::make_unique<std::shared_ptr<Asked>>(asked);
    if (!send(kAsk, message.get())) return false;
    (void)message.release();
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return asked->answered || stop_ || progress_.cancel; });
    return asked->answer;
}

std::shared_ptr<Worker::Asked> Worker::asked(LPARAM p) { return *std::unique_ptr<std::shared_ptr<Asked>>((std::shared_ptr<Asked>*)p); }

void Worker::answer(Asked& asked, Answer answer) {
    {
        std::lock_guard lock(mutex_);
        asked.answer = answer;
        asked.answered = true;
    }
    changed_.notify_all();
}

}
