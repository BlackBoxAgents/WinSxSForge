// The connection for an AI program on this PC, for debugging. It can only read: nothing here starts, stops, writes or changes anything, or takes a path.
// The AI program starts WinSxSForge.exe --ai and talks to it by MCP: JSON-RPC, one message in a line. That process asks the window through a named pipe
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace forge {

// ---- ai.cpp: what is said ----

struct Json {
    enum Kind { Null, Bool, Number, Text, List, Object } kind = Null;
    std::string text;                                     // of a text; a number or true as it was written
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;
    const Json* at(std::string_view name) const;          // nullptr: not there, or this is no object
};
Json readJson(std::string_view);                          // strict. Throws Error, also if it is too deep or has too many parts
std::string jsonText(std::string_view);                     // as a JSON text

// A copy of what the window shows, made on its thread. Names of people and paths are taken out only when it is told
struct AiState {
    std::wstring page, image, running, step, progress, status, error, result, work;           // work: only for the kind of its disk
    struct Update { std::wstring kb, version, kind, state; };
    std::vector<Update> updates;
};
struct AiAnswer { std::string text; bool error = false; };

std::wstring fileNamesOnly(const std::wstring& text);     // "C:\a\b.wim" is "b.wim", also within a text. After withoutNames: only that knows shares
bool isTool(std::string_view name);
AiAnswer answerTool(const AiState&, std::string_view tool, const Json* arguments);            // in the window's program, but not on its thread

class AiProtocol {                                        // MCP, as the AI program talks it
public:
    // call: a tool that is there. hello: the AI program has begun to talk
    AiProtocol(std::function<AiAnswer(const std::string& tool, const Json* arguments)> call, std::function<void()> hello) : call_(std::move(call)), hello_(std::move(hello)) {}
    std::string answer(std::string_view line);            // "" if there is none. Never throws Error
private:
    std::function<AiAnswer(const std::string&, const Json*)> call_;
    std::function<void()> hello_;
    bool begun_ = false;                                  // initialize was answered
};

// ---- aipipe.cpp: how it gets there ----

constexpr size_t kAiLine = 256 << 10;                     // the longest message from outside
constexpr int kAiClients = 4;

// The pipe is there as long as this is. It belongs to this user only, and its name is in a file that only this user can read.
// All is done by threads of its own, which get a copy of the state: whatever a client does, the window never waits for it
class AiServer {
public:
    explicit AiServer(std::function<void()> news);        // news: called by any thread when there are events. Must not wait. Throws Error
    static inline unsigned long idle = 60000;             // who asks nothing for so long gives its place to another, and connects again by itself. Tests shorten it
    ~AiServer();                                          // waits for half a second at most
    AiServer(const AiServer&) = delete;
    AiServer& operator=(const AiServer&) = delete;
    void set(AiState);
    std::vector<std::wstring> events();                   // for the log, since the last time
    int clients() const;
    struct Shared;
private:
    std::shared_ptr<Shared> shared_;
};

class AiClient {
public:
    AiClient();
    ~AiClient();
    void connect();                                       // tries it. Nothing is said if it does not work
    AiAnswer call(const std::string& tool, const Json* arguments);             // says what to do if there is no window that answers
private:
    struct Pipe;
    std::unique_ptr<Pipe> pipe_;
};

std::wstring aiFile();                                    // that has the name of the pipe
bool isElevated();                                        // this program runs as administrator
int runAi();                                              // --ai: until stdin is closed. Never opens a window
std::string jsonOf(const Json&);

}
