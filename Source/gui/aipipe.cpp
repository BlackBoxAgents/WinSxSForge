#include "ai.h"
#include "diag.h"
#include "folder.h"
#include "model.h"
#include "util.h"
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

namespace forge {

namespace {

constexpr DWORD kPatience = 5000, kAnswerTime = 15000;    // for the rest of a message that has begun, or for taking an answer; for getting one
constexpr size_t kAnswer = 2 << 20;                       // the longest one, much more than any tool has
const std::wstring kPipe = L"\\\\.\\pipe\\WinSxSForge-ai-";

KeptHandle event(bool byHand) { return KeptHandle(CreateEventW(nullptr, byHand, FALSE, nullptr)); }

// Starts something with an OVERLAPPED and waits for it. How many bytes it moved, or nothing if it failed, took too long, or stop was set. Nothing is under way when it returns
template <class F> std::optional<DWORD> wait(HANDLE pipe, HANDLE stop, DWORD most, F start) {
    const auto done = event(true);
    if (!done) return {};
    OVERLAPPED o{};
    o.hEvent = done.get();
    const bool begun = start(&o);
    if (const auto error = GetLastError(); !begun && error != ERROR_IO_PENDING) return error == ERROR_PIPE_CONNECTED ? std::optional<DWORD>(0) : std::nullopt;
    const HANDLE both[] = {done.get(), stop};
    const bool ended = WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, most) == WAIT_OBJECT_0;
    if (!ended) CancelIoEx(pipe, &o);
    DWORD n = 0;
    return GetOverlappedResult(pipe, &o, &n, TRUE) && ended ? std::optional(n) : std::nullopt;
}

bool sendLine(HANDLE pipe, HANDLE stop, std::string text) {
    text += '\n';
    const auto end = GetTickCount64() + kPatience;
    for (size_t at = 0; at < text.size();) {
        const auto now = GetTickCount64();
        const auto n = now < end ? wait(pipe, stop, (DWORD)(end - now), [&](OVERLAPPED* o) { return WriteFile(pipe, text.data() + at, (DWORD)std::min<size_t>(text.size() - at, 16 << 10), nullptr, o); }) : std::nullopt;
        if (!n || !*n) return false;
        at += *n;
    }
    return true;
}

// One line. first: how long it may take until it begins. What comes behind the line stays in rest
bool takeLine(HANDLE pipe, HANDLE stop, DWORD first, size_t most, std::string& rest, std::string& line) {
    char part[16 << 10];
    ULONGLONG end = rest.empty() ? 0 : GetTickCount64() + kPatience;
    for (;;) {
        if (const auto cut = rest.find('\n'); cut != rest.npos) { line = rest.substr(0, cut); rest.erase(0, cut + 1); return true; }
        const auto now = GetTickCount64();
        if (rest.size() > most || (end && now >= end)) return false;
        const auto n = wait(pipe, stop, end ? (DWORD)(end - now) : first, [&](OVERLAPPED* o) { return ReadFile(pipe, part, sizeof part, nullptr, o); });
        if (!n || !*n) return false;
        if (!end) end = GetTickCount64() + kPatience;
        rest.append(part, *n);
    }
}

std::wstring programOf(HANDLE process) {
    std::wstring file(32768, L'\0');
    DWORD n = (DWORD)file.size();
    file.resize(QueryFullProcessImageNameW(process, 0, file.data(), &n) ? n : 0);
    return file;
}
// Keeps out mistakes and other programs. It is no wall against a hostile program of the same user: that can start this one too, or change its memory
bool isOurs(ULONG id) {
    const KeptHandle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id));
    const auto its = p ? programOf(p.get()) : L"";
    return !its.empty() && NoCaseEqual()(its, programOf(GetCurrentProcess()));
}

struct Security {                                         // for this user only, and not for programs with less rights, such as a browser's
    PSECURITY_DESCRIPTOR all = nullptr;
    Security() {
        const auto me = thisUser();
        LPWSTR sid = nullptr;
        if (me.empty() || !ConvertSidToStringSidW((PSID)me.data(), &sid)) throw Error("Windows does not tell who you are.");
        const auto text = L"D:P(A;;FA;;;" + std::wstring(sid) + L")S:(ML;;NWNRNX;;;ME)";
        LocalFree(sid);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text.c_str(), SDDL_REVISION_1, &all, nullptr)) throw Error(errorText("Cannot make the rights of", L"the pipe", GetLastError()));
    }
    ~Security() { LocalFree(all); }
    Security(const Security&) = delete;
    Security& operator=(const Security&) = delete;
};

std::wstring newName() {
    uint8_t random[16];
    if (BCryptGenRandom(nullptr, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) throw Error("Windows gives no random number.");
    wchar_t text[33];
    for (int i = 0; i < 16; i++) swprintf(text + i * 2, 3, L"%02x", random[i]);
    return kPipe + text;
}

const AiAnswer kNobody{"WinSxSForge is not running on this PC, or its connection for AI programs is off. The user can turn it on: start WinSxSForge, open the menu at the top left, choose Settings, turn on debug mode, press AI connection, and turn on the switch there. It is off again after each start of the program.", true};

}

std::wstring aiFile() { return joinPath(settingsDir(), L"ai.txt"); }

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return true;
    const KeptHandle kept(token);
    TOKEN_ELEVATION is{};
    DWORD n = 0;
    return !GetTokenInformation(token, TokenElevation, &is, sizeof is, &n) || is.TokenIsElevated;
}

// ---------------------------------------------------------------- The side of the window

struct AiServer::Shared {
    KeptHandle stop = event(true);
    std::function<void()> news;
    std::mutex mutex;                                     // of all up to lost
    std::shared_ptr<const AiState> state = std::make_shared<AiState>();
    std::vector<std::wstring> events;
    std::set<ULONG> asleep;                               // programs that were let go because they asked nothing. The log says nothing of that, nor when they are back
    size_t lost = 0;
    std::atomic<int> clients = 0, threads = 0;

    void say(const std::wstring& text) {
        {
            std::lock_guard lock(mutex);
            if (events.size() < 200) events.push_back(text);
            else lost++;                                  // the window is busy: it must not cost memory without end
        }
        news();
    }
    std::string answer(const std::string& line) {
        AiAnswer a;
        try {
            const auto asked = readJson(line);
            const auto tool = asked.at("tool");
            if (!tool || tool->kind != Json::Text) throw Error("The question cannot be read.");
            say(isTool(tool->text) ? L"AI connection: " + wide(tool->text) : L"AI connection: a tool that does not exist");
            std::shared_ptr<const AiState> now;
            { std::lock_guard lock(mutex); now = state; }
            a = answerTool(*now, tool->text, asked.at("arguments"));
        }
        catch (const std::exception& e) { a = {std::string("WinSxSForge cannot answer: ") + e.what(), true}; }
        return "{\"text\":" + jsonText(a.text) + ",\"error\":" + (a.error ? "true" : "false") + "}";
    }
    void talk(HANDLE pipe) {
        ULONG id = 0;
        if (!GetNamedPipeClientProcessId(pipe, &id) || !isOurs(id)) {
            say(L"AI connection: another program was refused");
            WaitForSingleObject(stop.get(), 1000);        // not as fast as it can ask
            return;
        }
        struct Here {
            Shared& s; const ULONG id; bool sleeps = false;
            Here(Shared& x, ULONG i) : s(x), id(i) {
                bool back;
                { std::lock_guard lock(s.mutex); back = s.asleep.erase(id); }
                s.clients++;
                if (back) s.news(); else s.say(L"AI connection: an AI program has connected");
            }
            ~Here() {
                s.clients--;
                try {
                    if (sleeps) { { std::lock_guard lock(s.mutex); s.asleep.insert(id); } s.news(); }
                    else s.say(L"AI connection: an AI program has gone");
                }
                catch (...) {}
            }
        } here(*this, id);
        std::string rest, line;
        // 20 calls a second at most
        while (takeLine(pipe, stop.get(), AiServer::idle, kAiLine, rest, line)) if (!sendLine(pipe, stop.get(), answer(line)) || WaitForSingleObject(stop.get(), 50) != WAIT_TIMEOUT) return;
        here.sleeps = rest.empty() && WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT && PeekNamedPipe(pipe, nullptr, 0, nullptr, nullptr, nullptr);         // it is still there
    }
    void serve(HANDLE pipe) {
        while (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT) {
            if (wait(pipe, stop.get(), INFINITE, [&](OVERLAPPED* o) { return ConnectNamedPipe(pipe, o); })) try { talk(pipe); } catch (...) {}         // nothing of a client may end the program
            else WaitForSingleObject(stop.get(), 100);    // a client that was gone at once
            DisconnectNamedPipe(pipe);
        }
    }
};

AiServer::AiServer(std::function<void()> news) : shared_(std::make_shared<Shared>()) {
    if (isElevated()) throw Error("This does not work while WinSxSForge runs as administrator. Close it, and start it without administrator rights.");
    if (!shared_->stop) throw Error("There is not enough memory.");
    shared_->news = std::move(news);
    const Security security;
    SECURITY_ATTRIBUTES with{sizeof with, security.all, FALSE};
    const auto name = newName(), file = aiFile();
    // All at once: with none left, nobody else can add one of this name
    std::vector<KeptHandle> pipes;
    for (int i = 0; i < kAiClients; i++) {
        HANDLE h = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (i ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE), PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, kAiClients, 64 << 10, 64 << 10, 0, &with);
        if (h == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot make", L"the pipe", GetLastError()));
        pipes.emplace_back(h);
    }
    std::error_code none;
    std::filesystem::create_directories(settingsDir(), none);
    DeleteFileW(file.c_str());                            // one that is there would keep its rights
    const HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, &with, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot write", file, GetLastError()));
    const auto text = utf8(name);
    DWORD n = 0;
    const bool ok = WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr) && n == text.size();
    CloseHandle(f);
    try {
        if (!ok) throw Error(errorText("Cannot write", file, GetLastError()));
        for (auto& p : pipes) {
            shared_->threads++;
            try { std::thread([s = shared_, pipe = std::make_shared<KeptHandle>(std::move(p))]() mutable { keepStackForCrash(); s->serve(pipe->get()); pipe->reset(); s->threads--; }).detach(); }
            catch (...) { shared_->threads--; throw; }
        }
    }
    catch (...) { SetEvent(shared_->stop.get()); DeleteFileW(file.c_str()); throw; }
}

AiServer::~AiServer() {
    SetEvent(shared_->stop.get());
    DeleteFileW(aiFile().c_str());
    // Nearly always they have ended at once. One that hangs in Windows ends later, and touches nothing of the window
    for (const auto end = GetTickCount64() + 500; shared_->threads && GetTickCount64() < end;) Sleep(5);
}

void AiServer::set(AiState state) {
    auto now = std::make_shared<const AiState>(std::move(state));
    std::lock_guard lock(shared_->mutex);
    shared_->state.swap(now);
}

std::vector<std::wstring> AiServer::events() {
    std::lock_guard lock(shared_->mutex);
    auto all = std::exchange(shared_->events, {});
    if (const auto lost = std::exchange(shared_->lost, 0)) all.push_back(L"AI connection: " + std::to_wstring(lost) + L" more");
    return all;
}

int AiServer::clients() const { return shared_->clients; }

// ---------------------------------------------------------------- The side of the AI program

struct AiClient::Pipe { KeptHandle handle; std::string rest; bool busy = false; };

AiClient::AiClient() : pipe_(std::make_unique<Pipe>()) {}
AiClient::~AiClient() = default;

void AiClient::connect() {
    auto& p = *pipe_;
    p.rest.clear(), p.busy = false, p.handle.reset();
    std::wstring name;
    try {
        if (settingsDir().empty() || !present(aiFile())) return;
        const auto bytes = readFile(aiFile());
        name = wide(std::string(bytes.begin(), bytes.end()));
    }
    catch (const std::exception&) { return; }
    if (name.size() != kPipe.size() + 32 || !name.starts_with(kPipe) || name.find_first_not_of(L"0123456789abcdef", kPipe.size()) != name.npos) return;
    // The other side may learn who asks, but may not act as this user
    const HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (h == INVALID_HANDLE_VALUE) { p.busy = GetLastError() == ERROR_PIPE_BUSY; return; }
    KeptHandle kept(h);
    ULONG id = 0;
    if (GetNamedPipeServerProcessId(h, &id) && isOurs(id)) p.handle = std::move(kept);
}

AiAnswer AiClient::call(const std::string& tool, const Json* arguments) {
    auto& p = *pipe_;
    const auto question = "{\"tool\":" + jsonText(tool) + (arguments ? ",\"arguments\":" + jsonOf(*arguments) : "") + "}";
    // The window can have been closed and opened since the last call. Asking twice does no harm: it only reads
    for (int tries = p.handle ? 2 : 1; tries--;) {
        if (!p.handle) connect();
        if (!p.handle) break;
        std::string line;
        if (sendLine(p.handle.get(), nullptr, question) && takeLine(p.handle.get(), nullptr, kAnswerTime, kAnswer, p.rest, line)) try {
            const auto a = readJson(line);
            if (const auto text = a.at("text"), error = a.at("error"); text && error) return {text->text, error->text == "true"};
        }
        catch (const std::exception&) {}
        p.handle.reset();                                 // a late answer would be taken for that of the next question
    }
    if (p.busy) return {"As many AI programs are connected already as WinSxSForge lets in. Close one of them.", true};
    return kNobody;
}

int runAi() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);                       // no window, whatever happens
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE || !out || out == INVALID_HANDLE_VALUE) return 1;
    AiClient window;
    AiProtocol talk([&](const std::string& tool, const Json* a) { return window.call(tool, a); }, [&] { window.connect(); });
    std::string line;
    auto part = std::vector<char>(64 << 10);
    for (DWORD n = 0; ReadFile(in, part.data(), (DWORD)part.size(), &n, nullptr) && n;) for (DWORD i = 0; i < n; i++) {
        if (part[i] != '\n') { if (line.size() <= kAiLine) line += part[i]; continue; }                         // one that is too long is not kept, but it is answered
        auto answer = talk.answer(line);
        line.clear();
        if (answer.empty()) continue;
        answer += '\n';
        for (size_t at = 0; at < answer.size();) {
            DWORD written = 0;
            if (!WriteFile(out, answer.data() + at, (DWORD)(answer.size() - at), &written, nullptr) || !written) return 0;
            at += written;
        }
    }
    return 0;
}

}
