// What an AI program can read of the window, while its connection is on
#include "frame.h"
#include "resource.h"
#include <algorithm>

namespace forge {

void Frame::setAi(bool on) {
    ai_.reset();
    if (on) try { ai_ = std::make_unique<AiServer>([w = window_] { PostMessageW(w, kAi, 0, 0); }); }
    catch (const std::exception& e) { tell(L"The AI connection could not be turned on.", wide(e.what())); }
    log(ai_ ? L"AI connection: on. An AI program on this PC can read what this program is doing" : L"AI connection: off");
    showFrame();
}

void Frame::aiNews() {
    if (!ai_) return;
    for (auto& e : ai_->events()) workers_[Net]->log(e);  // not of the heavy worker, whose last line is shown as its progress
    showFrame();
}

void Frame::tellAi() {
    if (!ai_) return;
    AiState s;
    const wchar_t* const pages[] = {L"Home", L"Updates", L"Apply", L"Copy"};
    s.page = pages[(int)page_], s.work = choices_.work, s.error = lastError_, s.status = main_.text(IDC_STATUS);
    if (loaded_) s.image = fileOf(loaded_->image.path) + L", " + loaded_->edition.name + L" " + versionOf(loaded_->edition) + L", " + buildOf(loaded_->edition) + (loaded_->staging ? L", being loaded" : L"");
    const bool heavy = busy_ != Busy::None;
    s.running = busy_ == Busy::Stage ? L"Making the temporary WinSxS folder" : busy_ == Busy::Build ? L"Building the WIM" : busy_ == Busy::Copy ? L"Copying the WIM" : busy_ == Busy::Download ? L"Downloading"
        : dropping_ ? L"Deleting a temporary WinSxS folder" : jobs_[Net] ? L"The catalog or a download" : jobs_[Light] ? L"Reading files" : L"";
    if (heavy || jobs_[Light]) {
        const auto news = workers_[heavy ? Heavy : Light]->takeNews();
        const auto step = news.step ? news.what : L"";
        s.step = busy_ == Busy::Build && run_ && run_->now < run_->steps.size() ? run_->steps[run_->now].text + (step.empty() ? L"" : L": " + step) : step;
        if (news.step && news.total) s.progress = std::to_wstring((int)(std::min(news.done, news.total) * 100.0 / news.total)) + L" % of this step";
        if (busy_ == Busy::Build && run_) s.progress += (s.progress.empty() ? L"" : L", ") + std::to_wstring((int)run_->best) + L" % of all";
    }
    if (result_) {
        s.result = result_->main;
        for (auto& r : result_->remarks) s.result += L" " + r;
        if (!result_->wim.empty()) s.result += L" " + fileOf(result_->wim);
    }
    if (!copied_.empty()) s.result += (s.result.empty() ? L"" : L" ") + (L"Copy: " + copied_);
    auto add = [&](const UpdateInfo& u, const wchar_t* state) { s.updates.push_back({u.kb.empty() ? fileOf(u.file) : u.kb, u.version, u.dotnet ? L".NET" : u.ubr ? L"Windows" : L"other", state}); };
    if (loaded_) {
        auto in = [&](auto& list, const std::wstring& file) { return std::ranges::any_of(list, [&](auto& u) { return NoCaseEqual()(u.file, file); }); };
        for (auto& r : added_) add(r.info, in(loaded_->in, r.info.file) ? L"in the temporary folder" : L"on the list, not in the folder yet");
        for (auto& u : loaded_->in) if (std::ranges::none_of(added_, [&](auto& r) { return NoCaseEqual()(r.info.file, u.file); })) add(u, L"in the temporary folder, but taken off the list");
    }
    ai_->set(std::move(s));
}

}
