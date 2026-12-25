// The thread that works, with a window that only takes its messages
#include "jobs_fakes.h"
#include "worker.h"

namespace {

struct Settings {                                         // log.txt goes there
    wchar_t old[MAX_PATH]{};
    Settings() { GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH); SetEnvironmentVariableW(L"LOCALAPPDATA", freshDir(L"worker").c_str()); }
    ~Settings() { SetEnvironmentVariableW(L"LOCALAPPDATA", old); }
};
struct Window {
    HWND h = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    ~Window() { DestroyWindow(h); }
    // The next message of that kind; none after some seconds
    std::optional<LPARAM> next(UINT wanted, int ms = 3000) {
        for (const auto until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(10))
            for (MSG m; PeekMessageW(&m, h, 0, 0, PM_REMOVE);) if (m.message == wanted) return m.lParam;
        return {};
    }
};

}

TEST(worker_question_nobody_answers) {                    // it was queued behind "Stop and close?", and dropped with it
    Settings s;
    Window w;
    Worker worker(w.h);
    bool answer = true, cancelled = false;
    worker.post([&](Progress& p) { answer = bool(worker.ask({L"Go on?", L"more"})); p.check(); }, [&](std::exception_ptr e) { cancelled = e != nullptr; });
    auto l = w.next(Worker::kAsk);
    CHECK(l.has_value());
    if (!l) return;
    auto asked = Worker::asked(*l);
    worker.cancel();
    auto done = w.next(Worker::kDone);
    CHECK(done.has_value());
    if (!done) return;
    Worker::done(*done);
    CHECK(cancelled && !answer);
    CHECK(asked->question.main == L"Go on?");
    worker.answer(*asked, true);                          // too late: nothing happens
    worker.post([&](Progress&) { answer = bool(worker.ask({L"Again?", L""})); }, [](auto) {});       // a Cancel is for one job only
    l = w.next(Worker::kAsk);
    CHECK(l.has_value());
    if (!l) return;
    worker.answer(*Worker::asked(*l), true);
    CHECK((done = w.next(Worker::kDone)).has_value());
    if (done) Worker::done(*done);
    CHECK(answer);
}
TEST(worker_three_answers) {
    Settings s;
    Window w;
    Worker worker(w.h);
    std::vector<Answer::Kind> got;
    for (auto kind : {Answer::No, Answer::Yes, Answer::Retry}) {
        worker.post([&](Progress&) { got.push_back(worker.ask({L"It failed", L"", true, true}).kind); }, [](auto) {});
        auto l = w.next(Worker::kAsk);
        CHECK(l.has_value());
        if (!l) return;
        auto asked = Worker::asked(*l);
        CHECK(asked->question.retry && asked->question.goOn);
        worker.answer(*asked, kind);
        CHECK((l = w.next(Worker::kDone)).has_value());
        if (l) Worker::done(*l);
        CHECK(got.back() == kind);
    }
}
TEST(worker_keeps_the_pc_awake) {                         // a build takes longer than the PC waits before it sleeps
    Settings s;
    Window w;
    Worker worker(w.h);
    EXECUTION_STATE during = 0;
    worker.post([&](Progress&) { during = SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }, [](auto) {});
    auto l = w.next(Worker::kDone);
    CHECK(l.has_value() && (during & ES_SYSTEM_REQUIRED) && !(during & ES_DISPLAY_REQUIRED));
    if (l) Worker::done(*l);
}
TEST(worker_news_are_of_the_job_that_runs) {              // else a bar begins where the last one ended
    Settings s;
    Window w;
    Worker worker(w.h);
    worker.post([](Progress& p) { p.step(L"Deleting", 9, 10); }, [](auto) {});
    auto l = w.next(Worker::kDone);
    CHECK(l.has_value() && worker.takeNews().step);
    if (l) Worker::done(*l);
    bool before = true;
    worker.post([&](Progress&) { before = worker.takeNews().step; }, [](auto) {});
    l = w.next(Worker::kDone);
    CHECK(l.has_value() && !before);
    if (l) Worker::done(*l);
}
