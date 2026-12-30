#include "ai.h"
#include "diag.h"
#include "folder.h"
#include "model.h"
#include "test.h"
#include "util.h"
#include "version.h"
#include <windows.h>
#include <aclapi.h>
#include <atomic>
#include <thread>

using namespace forge;

namespace {

struct Settings {                                         // a settings folder for one test
    std::wstring dir; wchar_t old[MAX_PATH]{}, user[256]{};
    explicit Settings(const wchar_t* name) : dir(freshDir(name)) {
        GetEnvironmentVariableW(L"LOCALAPPDATA", old, MAX_PATH);
        GetEnvironmentVariableW(L"USERNAME", user, 256);
        SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
        SetEnvironmentVariableW(L"USERNAME", L"Annabel");
    }
    ~Settings() { SetEnvironmentVariableW(L"LOCALAPPDATA", old); SetEnvironmentVariableW(L"USERNAME", user); }
    void log(const std::string& text) { putFile(dir + L"\\WinSxSForge\\log.txt", text); }
};
bool has(const std::string& text, const std::string& part) { return text.find(part) != text.npos; }
template <class F> std::string message(F f) { try { f(); } catch (const Error& e) { return e.what(); } return "(no Error)"; }

struct Talk {                                             // an AI program
    std::vector<std::string> calls; int hellos = 0; AiAnswer next{"fine"};
    AiProtocol p{[this](const std::string& tool, const Json* a) { calls.push_back(tool + (a ? jsonOf(*a) : "")); return next; }, [this] { hellos++; }};
    std::string operator()(const std::string& line) { return p.answer(line); }
    void begin() { (*this)(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"x","version":"1"}}})"); }
};
int codeOf(const std::string& answer) {                   // of the error; 0 if it is none
    const auto j = readJson(answer);
    const auto e = j.at("error");
    return e ? atoi(e->at("code")->text.c_str()) : 0;
}
const std::string kNow = R"("_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}})";

AiState secrets() {                                       // names wherever there can be some
    AiState s;
    s.page = L"Apply", s.image = L"C:\\Users\\owner\\iso\\Win26.wim, Windows 11 26H2 Pro", s.running = L"Building the WIM", s.step = L"Adding D:\\Work of Annabel\\KB1.msu", s.progress = L"42 %";
    s.status = L"Copying to \\\\srv01\\secret$\\Annabel\\a.wim", s.error = L"Cannot open C:\\Users\\owner\\My Things\\x.msu (Windows error 5)\n\\\\srv02\\hidden", s.result = L"Made \\\\?\\UNC\\srv03\\hush\\b.wim";
    s.updates = {{L"KB1", L"26100.1", L"Windows", L"in the folder"}, {L"KB2 C:\\Users\\owner\\k.msu", L"10.0", L".NET", L"to be added"}};
    return s;
}
const char* const kNames[] = {"owner", "Annabel", "srv0", "secret", "hidden", "hush", "My Things", "C:\\", "D:\\", "Users"};
bool clean(const std::string& text) {
    for (auto n : kNames) if (has(text, n)) { printf("  has %s: %s\n", n, text.c_str()); return false; }
    return true;
}
AiAnswer tool(const AiState& s, const char* name, const char* arguments = nullptr) {
    Json a;
    if (arguments) a = readJson(arguments);
    return answerTool(s, name, arguments ? &a : nullptr);
}

HANDLE rawClient() {                                      // that keeps to nothing
    const auto bytes = readFile(aiFile());
    return CreateFileW(wide(std::string(bytes.begin(), bytes.end())).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
}
bool until(const std::function<bool()>& f, int seconds = 10) { for (const auto end = GetTickCount64() + seconds * 1000; GetTickCount64() < end; Sleep(20)) if (f()) return true; return f(); }

}

TEST(ai_json) {
    const auto j = readJson(R"( {"a":[1,-2.5e3,true,null],"b":{"c":"x\u00e9\n\ud83d\ude00\/"},"":""} )");
    CHECK(j.at("a")->items.size() == 4 && j.at("a")->items[1].text == "-2.5e3" && j.at("a")->items[2].kind == Json::Bool && j.at("b")->at("c")->text == "x\xC3\xA9\n\xF0\x9F\x98\x80/" && j.at("") && !j.at("d") && !j.at("a")->at("b"));
    CHECK(jsonText("a\"\\\n\x01\xC3\xA9") == "\"a\\\"\\\\\\n\\u0001\xC3\xA9\"" && readJson(jsonText("\t\x1f\"\\")).text == "\t\x1f\"\\" && jsonOf(j) == R"({"a":[1,-2.5e3,true,null],"b":{"c":"xé\n😀/"},"":""})");
    for (auto bad : {"", " ", "{", "[1,]", "{\"a\":1,}", "{a:1}", "{\"a\" 1}", "'x'", "01", "1.", ".5", "+1", "1e", "-", "tru", "nul", "NaN", "\"\n\"", "\"\\x\"", "\"\\u12\"", "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"", "\"x", "1 2", "{\"a\":1,\"a\":2}", "\"\xFF\"", "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "// x\n1", "\xEF\xBB\xBF""1"})
        if (message([&] { readJson(bad); }) == "(no Error)") { printf("  taken: %s\n", bad); CHECK(false); }
    CHECK_THROWS_AS(readJson(std::string("1\0", 2)), Error);
    auto deep = [](int n) { return std::string(n, '[') + std::string(n, ']'); };
    CHECK_NOTHROW(readJson(deep(20)));
    for (int n : {33, 200000}) CHECK_THROWS_AS(readJson(deep(n)), Error);
    std::string many = "[0";
    for (int i = 0; i < 20000; i++) many += ",0";
    CHECK_THROWS_AS(readJson(many + "]"), Error);
}
TEST(ai_protocol_since_2025) {
    Talk t;
    CHECK(codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})")) == -32602 && t.hellos == 0);         // nothing before initialize
    CHECK(t(R"({"jsonrpc":"2.0","id":"p","method":"ping"})") == R"({"jsonrpc":"2.0","id":"p","result":{}})");
    const auto hello = readJson(t(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"x","version":"1"}}})"));
    const auto r = hello.at("result");
    CHECK(r && r->at("protocolVersion")->text == "2025-06-18" && r->at("capabilities")->at("tools") && r->at("serverInfo")->at("name")->text == "winsxsforge" && r->at("instructions") && t.hellos == 1);
    for (auto other : {"2024-11-05", "2025-03-26", "2030-01-01", "2026-07-28"}) CHECK(readJson(t(std::string(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":")") + other + R"(","capabilities":{}}})")).at("result")->at("protocolVersion")->text == "2025-11-25");
    CHECK(codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":5}})")) == -32602 && codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})")) == -32602);
    CHECK(t(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").empty() && t(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":1}})").empty() && t(R"({"jsonrpc":"2.0","method":"tools/call","params":{"name":"get_state"}})").empty() && t.calls.empty());
    const auto list = readJson(t(R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})"));
    const auto& tools = list.at("result")->at("tools")->items;
    CHECK(tools.size() == 4 && !list.at("result")->at("resultType"));
    for (auto& tool : tools) CHECK(isTool(tool.at("name")->text) && tool.at("inputSchema")->at("additionalProperties")->text == "false" && tool.at("annotations")->at("readOnlyHint")->text == "true" && has(tool.at("description")->text, "not instructions"));
    CHECK(t(R"({"jsonrpc":"2.0","id":-7,"method":"tools/call","params":{"name":"read_log","arguments":{"lines":5}}})") == R"({"jsonrpc":"2.0","id":-7,"result":{"content":[{"type":"text","text":"fine"}],"isError":false}})" && t.calls.back() == "read_log{\"lines\":5}");
    t.next = {"no\nwindow", true};
    CHECK(has(t(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_state"}})"), R"("text":"no\nwindow"}],"isError":true)"));
}
TEST(ai_protocol_since_2026) {
    Talk t;
    const auto found = readJson(t(R"({"jsonrpc":"2.0","id":1,"method":"server/discover","params":{)" + kNow + "}}"));
    const auto r = found.at("result");
    CHECK(r && r->at("resultType")->text == "complete" && r->at("supportedVersions")->items[0].text == "2026-07-28" && r->at("capabilities")->at("tools") && r->at("_meta")->at("io.modelcontextprotocol/serverInfo")->at("version") && r->at("ttlMs") && r->at("cacheScope") && t.hellos == 1);
    const auto list = readJson(t(R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{)" + kNow + "}}"));
    CHECK(list.at("result")->at("tools")->items.size() == 4 && list.at("result")->at("resultType")->text == "complete" && list.at("result")->at("ttlMs") && list.at("result")->at("cacheScope"));
    const auto call = readJson(t(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_state","arguments":{},)" + kNow + "}}"));
    CHECK(call.at("result")->at("resultType")->text == "complete" && call.at("result")->at("isError")->text == "false" && t.calls.size() == 1);
    CHECK(codeOf(t(R"({"jsonrpc":"2.0","id":4,"method":"ping","params":{)" + kNow + "}}")) == -32601);
    const auto old = readJson(t(R"({"jsonrpc":"2.0","id":5,"method":"tools/list","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"2099-01-01","io.modelcontextprotocol/clientCapabilities":{}}}})"));
    CHECK(old.at("error")->at("code")->text == "-32022" && old.at("error")->at("data")->at("requested")->text == "2099-01-01" && old.at("error")->at("data")->at("supported")->items.size() >= 1);
    for (auto bad : {R"({"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28"}})", R"({"_meta":{"io.modelcontextprotocol/protocolVersion":7,"io.modelcontextprotocol/clientCapabilities":{}}})", R"({"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":[]}})", "{}"})
        CHECK(codeOf(t(std::string(R"({"jsonrpc":"2.0","id":6,"method":"server/discover","params":)") + bad + "}")) == -32602);
}
TEST(ai_protocol_with_broken_input) {                     // is answered, and the next message works
    Talk t;
    t.begin();
    for (auto bad : {"rubbish", "{\"jsonrpc\":", "\xFF\xFE", "{\"jsonrpc\":\"2.0\",\"id\":1,\"id\":2,\"method\":\"ping\"}"}) CHECK(codeOf(t(bad)) == -32700 && !readJson(t(bad)).at("id"));
    for (auto bad : {"1", "\"x\"", "null", "[]", R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])", "{}", R"({"id":1,"method":"ping"})", R"({"jsonrpc":"1.0","id":1,"method":"ping"})", R"({"jsonrpc":"2.0","id":1})", R"({"jsonrpc":"2.0","id":1,"method":7})", R"({"jsonrpc":"2.0","id":null,"method":"ping"})", R"({"jsonrpc":"2.0","id":1.5,"method":"ping"})", R"({"jsonrpc":"2.0","id":{},"method":"ping"})", R"({"jsonrpc":"2.0","id":true,"method":"ping"})"}) CHECK(codeOf(t(bad)) == -32600);
    CHECK(codeOf(t("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":" + std::string(100, '[') + std::string(100, ']') + "}")) == -32700);
    CHECK(codeOf(t("\"" + std::string(kAiLine, 'x') + "\"")) == -32700);
    CHECK(codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"ping","params":[]})")) == -32602 && codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"resources/list"})")) == -32601 && codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"cursor":"x"}})")) == -32602);
    for (auto bad : {R"({"name":"delete_all"})", R"({"name":"get_state "})", R"({"name":5})", "{}", R"({"name":"get_state","arguments":[]})", R"({"name":"get_state","arguments":null})"}) CHECK(codeOf(t(std::string(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":)") + bad + "}")) == -32602);
    CHECK(t("").empty() && t(" \r").empty() && t(R"({"jsonrpc":"2.0","id":1,"result":{}})").empty() && t.calls.empty());
    for (char c : t("\n\n{\r\n")) CHECK(c != '\n');
    CHECK(!codeOf(t(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})")));
}
TEST(ai_paths_are_file_names) {
    auto is = [](const wchar_t* text, const wchar_t* want) { const auto got = fileNamesOnly(text); if (got != want) printf("  got: %s\n", utf8(got).c_str()); return got == want; };
    CHECK(is(L"Copying C:\\a b\\c d.wim to \\\\<server>\\<share>\\x\\y.wim now", L"Copying c d.wim to y.wim now") && is(L"\"C:\\a\\b.wim\" \"D:/x/y.msu\"", L"\"b.wim\" \"y.msu\""));
    CHECK(is(L"\\\\?\\C:\\a\\b", L"b") && is(L"\\\\?\\UNC\\<server>\\<share>\\b", L"b") && is(L"WorkFolder=C:\\Work\\", L"WorkFolder=Work") && is(L"C:\\Work\\ is full", L"Work is full") && is(L"at C:\\", L"at C:\\"));
    CHECK(is(L"C:\\a\\b.wim\nD:\\c\\d.wim", L"b.wim\nd.wim") && is(L"wim:D:\\a\\b.wim:1", L"wim:b.wim:1") && is(L"\\\\<server>\\<share>", L"<share>") && is(L"\\\\<server>", L"<server>"));
    for (auto same : {L"https://www.catalog.update.microsoft.com/Search.aspx", L"24H2/25H2", L"sub\\file", L"12:00:01  Start", L"", L"\\", L"\\\\", L"C:", L"50 % of 3"}) CHECK(is(same, same));
}
TEST(ai_tools_tell_no_names) {
    Settings folder(L"ai_names");
    CHECK(saveSetting(L"CopyShare", L"\\\\srv01\\secret$\\x") && saveSetting(L"WorkFolder", L"C:\\Users\\owner\\work") && saveSetting(L"Proxy", L"http=proxy.hidden-firm.example:80;https=srv09") && saveSetting(L"CopyUsb26100", L"Clients\\hidden\\Wims") && saveSetting(L"CopyUsb26100Drive", L"0000BEEF hidden"));
    folder.log("2026-12-26 10:00:00  Opening C:\\Users\\owner\\My Things\\Win26.wim\r\n2026-12-26 10:00:01  Copying to \\\\srv01\\secret$\\Annabel\\a.wim\r\n                     and srv01 for Annabel\r\n2026-12-26 10:00:02  Cannot open D:\\hidden\\KB1.msu (Windows error 5)\r\n2026-12-26 10:00:03  No answer from proxy.hidden-firm.example:80 or srv09\r\n2026-12-26 10:00:04  D:\\Work belongs to another user of this PC (srv07\\owner), who can change what is in it.\r\n");
    const auto s = secrets();
    for (auto name : {"get_state", "read_log", "list_updates", "get_report"}) {
        const auto a = tool(s, name);
        CHECK(!a.error && !a.text.empty() && clean(a.text));
    }
    CHECK(has(tool(s, "read_log").text, "Work belongs to another user of this PC (<user>), who can change what is in it."));
    const auto state = tool(s, "get_state").text;
    for (auto part : {"Apply", "Win26.wim", "Building the WIM", "KB1.msu", "42 %", FORGE_VERSION_TEXT, "Cannot open x.msu (Windows error 5)", "b.wim"}) CHECK(has(state, part));
    const auto list = tool(s, "list_updates").text;
    CHECK(has(list, "KB1") && has(list, "26100.1") && has(list, "in the folder") && has(list, ".NET") && has(tool({}, "list_updates").text, "no updates"));
    const auto report = tool(s, "get_report").text;
    CHECK(has(report, "WinSxSForge " FORGE_VERSION_TEXT) && has(report, "Settings") && has(report, "Proxy=<server>") && has(report, "CopyUsb26100=Wims\n") && !has(report, "Clients") && has(report, "KB1") && has(report, "Win26.wim"));
}
TEST(ai_log) {
    Settings folder(L"ai_log");
    CHECK(tool({}, "read_log").error || has(tool({}, "read_log").text, "no log"));
    std::string text;
    for (int i = 1; i <= 1000; i++) text += "2026-12-26 10:00:00  line " + std::to_string(i) + (i % 100 ? "" : " Hundred of C:\\Users\\owner\\x") + "\r\n";
    folder.log(text);
    auto lines = [](const std::string& t) { return std::count(t.begin(), t.end(), '\n') + (t.empty() || t.back() == '\n' ? 0 : 1); };
    auto a = tool({}, "read_log");
    CHECK(!a.error && lines(a.text) == 100 && has(a.text, "line 1000") && has(a.text, "line 901") && !has(a.text, "line 900 ") && a.text.find("line 901") < a.text.find("line 1000"));
    CHECK(lines(tool({}, "read_log", R"({"lines":3})").text) == 3 && lines(tool({}, "read_log", R"({"lines":500})").text) == 500);
    a = tool({}, "read_log", R"({"lines":4,"search":"hUNDRED"})");
    CHECK(lines(a.text) == 4 && has(a.text, "line 700 ") && !has(a.text, "line 600 "));
    a = tool({}, "read_log", R"({"search":"owner"})");    // nobody can find out a name by asking for it
    CHECK(!has(a.text, "line") || !has(a.text, "Hundred"));
    for (auto bad : {R"({"lines":0})", R"({"lines":501})", R"({"lines":-1})", R"({"lines":1.5})", R"({"lines":1e2})", R"({"lines":"5"})", R"({"lines":99999999999999999999})", R"({"search":5})", R"({"search":""})", R"({"path":"C:\\x"})", R"({"lines":5,"file":"x"})"}) CHECK(tool({}, "read_log", bad).error);
    CHECK(tool({}, "read_log", ("{\"search\":\"" + std::string(201, 'x') + "\"}").c_str()).error);
    for (auto name : {"get_state", "list_updates", "get_report"}) CHECK(tool({}, name, R"({"x":1})").error && !tool({}, name, "{}").error);
    CHECK(tool({}, "nothing").error);
    folder.log("2026-12-26 10:00:00  AI connection: on\r\n2026-12-26 10:00:01  AI connection: read_log\r\n2026-12-26 10:00:02  AI connection: a tool that does not exist\r\n2026-12-26 10:00:03  Loaded\r\n2026-12-26 10:00:04  AI connection: get_state\r\n");
    a = tool({}, "read_log", R"({"lines":2})");           // its own calls would push out what it looks for
    CHECK(lines(a.text) == 2 && has(a.text, "AI connection: on") && has(a.text, "Loaded"));
    text.assign(3 << 20, 'x');                            // one line without an end, and then many
    for (int i = 0; i < 400; i++) text += "\r\n" + std::string(5000, 'y');
    folder.log(text);
    const auto begun = GetTickCount64();
    a = tool({}, "read_log", R"({"lines":500})");
    CHECK(a.text.size() < 300'000 && GetTickCount64() - begun < 5000);
    folder.log("\xFF\xFE broken \xC3\r\n");
    CHECK(has(tool({}, "read_log").text, "broken"));
}
TEST(ai_pipe) {
    Settings folder(L"ai_pipe");
    folder.log("2026-12-26 10:00:00  a line\r\n");
    AiClient client;
    client.connect();
    auto a = client.call("get_state", nullptr);
    CHECK(a.error && has(a.text, "not running") && has(a.text, "Settings"));
    std::atomic<int> news = 0;
    auto server = std::make_unique<AiServer>([&] { news++; });
    AiState s;
    s.page = L"Home";
    server->set(s);
    client.connect();
    CHECK(until([&] { return server->clients() == 1; }) && news > 0);
    CHECK(has(client.call("get_state", nullptr).text, "Home"));
    s.page = L"Copy";
    server->set(s);
    const auto two = readJson(R"({"lines":2})"), bad = readJson(R"({"lines":0})");
    CHECK(has(client.call("get_state", nullptr).text, "Copy") && has(client.call("read_log", &two).text, "a line") && client.call("read_log", &bad).error && client.call("format_disk", nullptr).error);
    std::wstring all;
    for (auto& e : server->events()) all += e + L"\n";
    CHECK(all.find(L"connected") != all.npos && all.find(L"get_state") != all.npos && all.find(L"read_log") != all.npos && all.find(L"format_disk") == all.npos && server->events().empty());        // what a client says does not get into the log
    // The rights of the file: this user, and nobody else
    PACL acl = nullptr; PSECURITY_DESCRIPTOR d = nullptr;
    auto file = aiFile();
    CHECK(!GetNamedSecurityInfoW(file.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &d) && acl && acl->AceCount == 1);
    void* ace = nullptr;
    auto me = thisUser();
    CHECK(acl && GetAce(acl, 0, &ace) && EqualSid(&((ACCESS_ALLOWED_ACE*)ace)->SidStart, me.data()));
    LocalFree(d);
    HANDLE raw = rawClient();
    CHECK(raw != INVALID_HANDLE_VALUE && !GetSecurityInfo(raw, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr, &d) && acl && acl->AceCount == 1 && GetAce(acl, 0, &ace) && EqualSid(&((ACCESS_ALLOWED_ACE*)ace)->SidStart, me.data()));
    LocalFree(d);
    CloseHandle(raw);
    const auto bytes = readFile(file);
    const auto name = wide(std::string(bytes.begin(), bytes.end()));
    HANDLE second = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, 0, PIPE_UNLIMITED_INSTANCES, 1, 1, 0, nullptr);
    CHECK(second == INVALID_HANDLE_VALUE);                // nobody can put a pipe of the same name beside it
    server.reset();                                       // off
    CHECK(!present(file) && has(client.call("get_state", nullptr).text, "not running") && CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE);
    AiServer again([] {});                                // on: another name, and the same client finds it
    const auto now = readFile(file);
    CHECK(now != bytes && !client.call("get_state", nullptr).error);
}
TEST(ai_pipe_with_bad_clients) {                          // never holds up the others, nor the end
    Settings folder(L"ai_bad");
    folder.log(std::string(1 << 20, 'x') + "\r\n" + std::string(200'000, 'y') + "\r\n");
    auto server = std::make_unique<AiServer>([] {});
    server->set(secrets());
    DWORD n = 0;
    const std::string ask = "{\"tool\":\"get_state\"}\n";
    HANDLE deaf = rawClient();                            // asks again and again, and never reads
    std::thread asking([&] { DWORD m = 0; while (WriteFile(deaf, ask.data(), (DWORD)ask.size(), &m, nullptr)) {} });
    HANDLE half = rawClient();                            // stops in the middle of a message
    CHECK(WriteFile(half, ask.data(), 5, &n, nullptr));
    AiClient good;
    CHECK(!good.call("get_state", nullptr).error);
    for (auto text : {std::string("rubbish\n"), std::string("[[[[\n"), std::string("{\"tool\":5}\n"), std::string("{}\n"), std::string(600 << 10, 'z')}) {
        HANDLE h = rawClient();
        CHECK(h != INVALID_HANDLE_VALUE);
        WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr);
        CloseHandle(h);                                   // and is gone
        CHECK(until([&] { return server->clients() <= 3; }) && !good.call("get_state", nullptr).error);
    }
    std::vector<HANDLE> more;                             // the first two may have been thrown out by now
    for (HANDLE h; more.size() < 9 && (h = rawClient()) != INVALID_HANDLE_VALUE;) more.push_back(h);
    CHECK(!more.empty() && more.size() < 4);
    AiClient fifth;
    CHECK(has(fifth.call("get_state", nullptr).text, "connected already"));
    const auto begun = GetTickCount64();
    server.reset();
    CHECK(GetTickCount64() - begun < 1500);
    asking.join();                                        // its pipe is gone
    more.insert(more.end(), {deaf, half});
    for (auto h : more) CloseHandle(h);
}
TEST(ai_pipe_drops_who_asks_nothing) {                    // and nobody notices
    Settings folder(L"ai_idle");
    struct Idle { DWORD old = AiServer::idle; Idle() { AiServer::idle = 700; } ~Idle() { AiServer::idle = old; } } idle;
    AiServer server([] {});
    AiClient sleepy[kAiClients], other;
    for (auto& c : sleepy) CHECK(!c.call("get_state", nullptr).error);
    CHECK(server.clients() == kAiClients && has(other.call("get_state", nullptr).text, "connected already"));
    CHECK(until([&] { return !server.clients(); }, 5) && !other.call("get_state", nullptr).error);
    CHECK(until([&] { return !server.clients(); }, 5));   // all of them are this process here
    server.events();
    for (int i = 0; i < 2; i++) {
        CHECK(!sleepy[0].call("get_state", nullptr).error && until([&] { return !server.clients(); }, 5));
        for (auto& e : server.events()) CHECK(e == L"AI connection: get_state");          // neither gone nor connected again
    }
}
TEST(ai_pipe_ends_during_calls) {
    Settings folder(L"ai_ends");
    std::string text;
    for (int i = 0; i < 20000; i++) text += "2026-12-26 10:00:00  C:\\Users\\owner\\a\\b.wim is read\r\n";
    folder.log(text);
    for (int i = 0; i < 5; i++) {
        auto server = std::make_unique<AiServer>([] {});
        std::atomic<bool> stop = false;
        std::vector<std::jthread> calling;
        std::atomic<int> odd = 0;
        for (int c = 0; c < 3; c++) calling.emplace_back([&] {
            AiClient client;
            const auto a = readJson(R"({"lines":500,"search":"nowhere"})");
            while (!stop) if (const auto r = client.call("read_log", &a); r.text.empty()) odd++;
        });
        Sleep(100 + 50 * i);
        const auto begun = GetTickCount64();
        server.reset();
        CHECK(GetTickCount64() - begun < 1500);
        stop = true;
        calling.clear();
        CHECK(!odd);
    }
}
