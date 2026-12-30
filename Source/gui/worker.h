// The one thread that does all work, so that the window never waits for a disk or the network
#pragma once
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>
#include "jobs.h"
#include "util.h"

namespace forge {

std::wstring stamp();                                     // "2026-12-22 14:05:09", now

class Worker {
public:
    // Posted to the window, which hands lParam to the function of that name
    static constexpr UINT kDone = WM_APP + 1, kCall = WM_APP + 2, kAsk = WM_APP + 3;

    explicit Worker(HWND window);
    ~Worker();                                            // only when no job is left that could ask something
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    // ---- For the thread of the window ----
    using Done = std::function<void(std::exception_ptr)>; // what the job threw, if anything; also Cancelled
    void post(std::function<void(Progress&)> work, Done done);
    void cancel();                                        // the running job and all that wait
    static void done(LPARAM);                             // calls the Done of the job
    static void call(LPARAM);
    struct Asked { Question question; bool answered = false; Answer answer = false; };                   // the last two are the worker's
    static std::shared_ptr<Asked> asked(LPARAM);          // to be called once for each kAsk
    void answer(Asked&, Answer);                            // does nothing if nobody waits for it any more
    struct News { std::vector<std::wstring> lines, warnings; std::wstring what; uint64_t done = 0, total = 0; bool step = false; };     // step: what is a step, not the last message
    News takeNews();                                      // what came since the last call; what and the numbers stay

    // ---- For both ----
    void log(const std::wstring&);                        // into the window and log.txt
    void debug(const std::wstring&);                      // into log.txt only, and only in debug mode

    // ---- For the jobs ----
    void inWindow(std::function<void()>);                 // runs it there, does not wait for it
    Answer ask(const Question&);                          // waits for the answer. A Cancel ends it with No: the question may never be shown then

private:
    struct Job { std::function<void(Progress&)> work; Done done; std::exception_ptr error; };
    void loop();
    bool send(UINT message, void* what) const;            // false if the window is gone
    void openLog();
    void write(const std::wstring& text);                 // a line into log.txt; with mutex_ held

    HWND window_;
    Progress progress_;
    std::mutex mutex_;                                    // of all below
    std::condition_variable changed_;
    std::deque<std::unique_ptr<Job>> waiting_;
    bool stop_ = false;
    News news_;
    std::wstring step_;                                   // the last one that debug mode has written
    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::thread thread_;
};

}
