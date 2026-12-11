// Tests of FastChat's core: no windows. Provider tests run against
// tests/mock_server.py when FASTCHAT_MOCK names its address
// (e.g. http://127.0.0.1:8765).

#include "core/attachments.h"
#include "core/chat_engine.h"
#include "core/code_tools.h"
#include "core/computer_tools.h"
#include "core/conversation_import.h"
#include "core/desktop.h"
#include "core/database.h"
#include "core/platform.h"
#include "core/providers/provider.h"
#include "core/providers/chatgpt_auth.h"
#include "core/settings.h"
#include "core/speech.h"
#include "core/notify.h"
#include "core/soundpack.h"
#include "core/sse.h"
#include "core/updater.h"
#include "core/util.h"

#include <miniz.h>
#include <sqlite3.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>

namespace fs = std::filesystem;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        g_checks++;                                                                    \
        if (!(cond)) {                                                                 \
            g_failures++;                                                              \
            std::cerr << "FAILED " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
        }                                                                              \
    } while (0)

#define CHECK_EQ(a, b)                                                                                     \
    do {                                                                                                   \
        g_checks++;                                                                                        \
        auto va = (a);                                                                                     \
        auto vb = (b);                                                                                     \
        if (!(va == vb)) {                                                                                 \
            g_failures++;                                                                                  \
            std::cerr << "FAILED " << __FILE__ << ":" << __LINE__ << ": " #a " == " #b " (" << va << " vs " \
                      << vb << ")\n";                                                                      \
        }                                                                                                  \
    } while (0)

static void TestSse() {
    std::vector<std::pair<std::string, std::string>> events;
    SseParser p([&](const std::string& e, const std::string& d) {
        events.emplace_back(e, d);
        return true;
    });
    std::string stream = "event: a\ndata: {\"x\":1}\n\n: keepalive\n\ndata: line1\r\ndata: line2\r\n\r\ndata: [DONE]\n\n";
    // Feed one byte at a time: events must not depend on how the network splits them.
    for (char c : stream) p.Feed(&c, 1);
    p.Finish();
    CHECK_EQ(events.size(), size_t{3});
    if (events.size() == 3) {
        CHECK_EQ(events[0].first, std::string("a"));
        CHECK_EQ(events[0].second, std::string("{\"x\":1}"));
        CHECK_EQ(events[1].second, std::string("line1\nline2"));
        CHECK_EQ(events[2].second, std::string("[DONE]"));
    }
    std::vector<std::string> lines;
    NdjsonParser n([&](const std::string& l) {
        lines.push_back(l);
        return true;
    });
    std::string nd = "{\"a\":1}\n{\"b\":2}\n{\"c\":3}";
    n.Feed(nd.data(), 5);
    n.Feed(nd.data() + 5, nd.size() - 5);
    n.Finish();
    CHECK_EQ(lines.size(), size_t{3});
}

static void TestUtil() {
    // Times in the messages list.
    const int64_t now = 1794500000;
    CHECK_EQ(FormatAgo(now - 10, now), std::string("just now"));
    CHECK_EQ(FormatAgo(now + 5, now), std::string("just now"));  // a clock a little ahead
    CHECK_EQ(FormatAgo(now - 60, now), std::string("1 minute ago"));
    CHECK_EQ(FormatAgo(now - 5 * 60 - 20, now), std::string("5 minutes ago"));
    CHECK_EQ(FormatAgo(now - 3 * 3600, now), std::string("3 hours ago"));
    CHECK_EQ(FormatAgo(now - 86400, now), std::string("1 day ago"));
    CHECK_EQ(FormatAgo(now - 15 * 86400, now), std::string("2 weeks ago"));
    CHECK_EQ(FormatAgo(now - 65 * 86400, now), std::string("2 months ago"));
    CHECK_EQ(FormatAgo(now - 800 * 86400, now), std::string("2 years ago"));
    CHECK_EQ(FormatClockTime(now - 60, now).size(), size_t{5});  // today: "14:32"
    CHECK_EQ(FormatClockTime(now - 3 * 86400, now), FormatLocalTime(now - 3 * 86400));  // other days: with the date
    // Folders as typed for a code conversation: names inside the base folder.
#ifdef _WIN32
    CHECK_EQ(ResolveFolder("FastChat", "C:\\dev", "C:\\Users\\me"), std::string("C:\\dev\\FastChat"));
    CHECK_EQ(ResolveFolder("games\\new one\\", "C:\\dev\\", ""), std::string("C:\\dev\\games\\new one"));
    CHECK_EQ(ResolveFolder("D:\\work\\app", "C:\\dev", ""), std::string("D:\\work\\app"));
    CHECK_EQ(ResolveFolder("\"C:\\My dev\\x\"", "", ""), std::string("C:\\My dev\\x"));
    CHECK_EQ(ResolveFolder("", "C:\\dev", ""), std::string("C:\\dev"));
    CHECK_EQ(ResolveFolder("~\\src", "C:\\dev", "C:\\Users\\me"), std::string("C:\\Users\\me\\src"));
    CHECK_EQ(ResolveFolder("C:\\", "", ""), std::string("C:\\"));
    CHECK_EQ(ResolveFolder("..\\other", "C:\\dev\\a", ""), std::string("C:\\dev\\other"));
#else
    CHECK_EQ(ResolveFolder("FastChat", "/Users/me/dev", "/Users/me"), std::string("/Users/me/dev/FastChat"));
    CHECK_EQ(ResolveFolder("/opt/app/", "/Users/me/dev", ""), std::string("/opt/app"));
    CHECK_EQ(ResolveFolder("~/src", "", "/Users/me"), std::string("/Users/me/src"));
    CHECK_EQ(ResolveFolder("/", "", ""), std::string("/"));
#endif
    CHECK_EQ(ResolveFolder("app", "", ""), std::string("app"));  // no base: as typed

    // Reasoning effort levels offered per provider and model.
    using Levels = std::vector<std::string>;
    CHECK(EffortLevelsFor("claude_code", "opus", nullptr) == Levels({"low", "medium", "high", "xhigh", "max"}));
    CHECK(EffortLevelsFor("codex", "gpt-5.5", nullptr) == Levels({"none", "low", "medium", "high", "xhigh"}));
    CHECK(EffortLevelsFor("freebuff", "deepseek-v4.1-flash-fast", nullptr).empty());
    ModelInfo plain;
    plain.id = "llama3";
    CHECK(EffortLevelsFor("ollama", "llama3", &plain).empty());  // does not think
    ModelInfo thinker = plain;
    thinker.reasoning = true;
    CHECK(EffortLevelsFor("ollama_cloud", "qwen3", &thinker) == Levels({"none", "high"}));
    CHECK(EffortLevelsFor("ollama_cloud", "gpt-oss:120b", &thinker) == Levels({"low", "medium", "high"}));
    CHECK(EffortLevelsFor("gemini", "gemini-2.5-pro", nullptr) == Levels({"none", "low", "medium", "high"}));
    CHECK(EffortLevelsFor("gemini", "gemini-3-pro", nullptr) == Levels({"low", "medium", "high"}));
    ModelInfo opus;
    opus.id = "claude-opus-5-5";
    opus.reasoning = true;
    opus.effortLevels = {"low", "medium", "high", "max"};
    CHECK(EffortLevelsFor("anthropic", "claude-opus-5-5", &opus) == Levels({"none", "low", "medium", "high", "max"}));
    CHECK(EffortLevelsFor("anthropic", "claude-unknown", nullptr) == Levels({"none", "low", "medium", "high"}));
    CHECK(EffortLevelsFor("openrouter", "x/y", nullptr) == Levels({"none", "low", "medium", "high", "xhigh"}));
    CHECK(EffortLevelsFor("openai", "o9", nullptr).back() == "max");
    CHECK_EQ(WideToUtf8(Utf8ToWide("héllo – 😀")), std::string("héllo – 😀"));
    CHECK_EQ(FormatThousands(1234567), std::string("1,234,567"));
    CHECK_EQ(FormatTokensShort(1000000), std::string("1M"));
    CHECK_EQ(FormatTokensShort(12345), std::string("12.3K"));
    CHECK_EQ(Base64Decode(Base64Encode("any carnal pleas")), std::string("any carnal pleas"));
    CHECK_EQ(OneLine("a\n\n  b\tc", 0), std::string("a b c"));
    CHECK_EQ(StripMarkdownForSpeech("## Title\n**bold** and [link](http://x)"), std::string("Title\nbold and link"));
    // Text that is not UTF-8 (a Latin-1 file, console output in an OEM code page,
    // overlong forms, encoded surrogates) is cleaned rather than sent as is.
    for (const std::string bad : {std::string("caf\xE9"), std::string("\xC0\x80"), std::string("a\xED\xA0\x80z"),
                                  std::string("\xF5\x80\x80\x80"), std::string("cut \xE2\x82")}) {
        CHECK(!IsValidUtf8(bad));
        CHECK(IsValidUtf8(SanitizeUtf8(bad)));
        json j = {{"content", bad}};
        bool threw = false;
        try {
            JsonDump(j);
        } catch (...) {
            threw = true;
        }
        CHECK(!threw);
    }
    CHECK(IsValidUtf8("caf\xC3\xA9 \xF0\x9F\x98\x80"));
    CHECK_EQ(SanitizeUtf8("caf\xE9!"), std::string("caf\xEF\xBF\xBD!"));
    // A lone surrogate from UTF-16 becomes the replacement character.
    CHECK(IsValidUtf8(WideToUtf8(std::wstring(1, static_cast<wchar_t>(0xD800)))));
    auto blocks = ExtractCodeBlocks("text\n```cpp\nint x;\n```\nmore");
    CHECK_EQ(blocks.size(), size_t{1});
    if (!blocks.empty()) CHECK_EQ(blocks[0], std::string("int x;\n"));
}

// Claude Code replies saved holding the session's running total as their cost:
// split into each run's own cost, in memory and in an older database.
static void TestAgentCostMigration(const std::string& dir) {
    auto reply = [](const std::string& session, double cost) {
        Message m;
        m.role = Role::Assistant;
        m.content = "r";
        m.usage.cost = cost;
        m.providerData["claude_code"] = {{"session_id", session}};
        return m;
    };
    std::vector<Message> list = {reply("a", 1.0), reply("a", -1), reply("a", 1.5), reply("b", 0.25), reply("a", 4.0),
                                 reply("b", 0.75)};
    std::vector<size_t> changed = SplitAgentRunningCosts(list);
    CHECK_EQ(changed.size(), size_t{5});  // not the one without a cost
    CHECK(std::abs(list[0].usage.cost - 1.0) < 1e-9);
    CHECK(std::abs(list[2].usage.cost - 0.5) < 1e-9);
    CHECK(std::abs(list[3].usage.cost - 0.25) < 1e-9);
    CHECK(std::abs(list[4].usage.cost - 2.5) < 1e-9);
    CHECK(std::abs(list[5].usage.cost - 0.5) < 1e-9);
    CHECK(std::abs(list[4].providerData["claude_code"].value("total_cost", 0.0) - 4.0) < 1e-9);
    CHECK(std::abs(AgentSessionCost(list, "a") - 4.0) < 1e-9);
    CHECK(std::abs(AgentSessionCost(list, "b") - 0.75) < 1e-9);
    CHECK_EQ(AgentSessionCost(list, "c"), 0.0);
    CHECK(SplitAgentRunningCosts(list).empty());  // only once

    // The same in a database from before (user_version 0), when it opens.
    std::string path = JoinPath(dir, "costs.db");
    {
        Database db;
        CHECK(db.Open(path));
        Conversation c;
        c.title = "Costs";
        CHECK(db.CreateConversation(c));
        for (double cost : {2.0, 3.0, 3.5}) {
            Message m = reply("s", cost);
            m.conversationId = c.id;
            CHECK(db.AddMessage(m));
        }
    }
    sqlite3* raw = nullptr;
    CHECK(sqlite3_open(path.c_str(), &raw) == SQLITE_OK);
    CHECK(sqlite3_exec(raw, "PRAGMA user_version = 0", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    Database db;
    CHECK(db.Open(path));
    auto convs = db.ListConversations();
    CHECK_EQ(convs.size(), size_t{1});
    if (!convs.empty()) {
        CHECK(std::abs(convs[0].totalCost - 3.5) < 1e-9);  // not 8.5
        auto saved = db.LoadMessages(convs[0].id);
        CHECK(saved.size() == 3 && std::abs(saved[1].usage.cost - 1.0) < 1e-9 && std::abs(saved[2].usage.cost - 0.5) < 1e-9);
    }
}

static void TestDatabase(const std::string& dir) {
    TestAgentCostMigration(dir);
    Database db;
    CHECK(db.Open(JoinPath(dir, "test.db")));
    Conversation c;
    c.title = "Test";
    c.type = ConversationType::Code;
    c.folder = dir;
    c.settings.model = "m1";
    c.settings.speech.speakResponses = 2;
    c.settings.events[static_cast<int>(EventId::ToolCall)].soundEnabled = false;
    CHECK(db.CreateConversation(c));
    CHECK(c.id > 0);
    Message m;
    m.conversationId = c.id;
    m.role = Role::Assistant;
    m.content = "hi";
    m.toolCalls.push_back({"call_1", "read_file", "{\"path\":\"a\"}"});
    m.usage.inputTokens = 100;
    m.usage.outputTokens = 10;
    m.usage.cost = 0.5;
    m.providerData["anthropic"] = {{"content", json::array({{{"type", "thinking"}, {"signature", "s"}}})}};
    CHECK(db.AddMessage(m));
    Message m2 = m;
    m2.usage.cost = 0.25;
    CHECK(db.AddMessage(m2));
    auto list = db.ListConversations();
    CHECK_EQ(list.size(), size_t{1});
    if (!list.empty()) {
        CHECK_EQ(list[0].messageCount, int64_t{2});
        CHECK(std::abs(list[0].totalCost - 0.75) < 1e-9);
        CHECK_EQ(list[0].settings.model, std::string("m1"));
        CHECK(list[0].settings.speech.speakResponses.value_or(-1) == 2);
        CHECK(list[0].settings.events[static_cast<int>(EventId::ToolCall)].soundEnabled.value_or(true) == false);
        CHECK(list[0].type == ConversationType::Code);
    }
    auto messages = db.LoadMessages(c.id);
    CHECK_EQ(messages.size(), size_t{2});
    if (!messages.empty()) {
        CHECK_EQ(messages[0].toolCalls.size(), size_t{1});
        CHECK_EQ(messages[0].toolCalls[0].name, std::string("read_file"));
        CHECK(messages[0].providerData.contains("anthropic"));
    }
    CHECK(db.DeleteMessagesFrom(c.id, messages[1].id));
    CHECK_EQ(db.LoadMessages(c.id).size(), size_t{1});
    CHECK(db.DeleteConversation(c.id));
    CHECK(db.ListConversations().empty());
    db.Close();
}

static void TestSecrets() {
    std::string stored = ProtectSecret("sk-secret-123");
    CHECK(stored.find("sk-secret") == std::string::npos);
    CHECK_EQ(UnprotectSecret(stored), std::string("sk-secret-123"));
    CHECK_EQ(UnprotectSecret("typed-by-hand"), std::string("typed-by-hand"));
}

static void TestCodeTools(const std::string& dir) {
    std::string root = JoinPath(dir, "project");
    fs::create_directories(PathFromUtf8(root));
    ToolContext ctx;
    ctx.root = root;
    ctx.commandApproval = "auto";
    auto run = [&](const std::string& name, const json& args) { return RunTool({"id", name, args.dump()}, ctx); };

    auto w = run("write_file", {{"path", "src/main.cpp"}, {"content", "int main(int argc, char** argv) {\n    return 0;\n}\n"}});
    CHECK(!w.error);
    auto r = run("read_file", {{"path", "src/main.cpp"}});
    CHECK(!r.error);
    CHECK(r.output.find("2\t    return 0;") != std::string::npos);
    auto e = run("edit_file", {{"path", "src/main.cpp"}, {"old_text", "return 0;"}, {"new_text", "return 1;"}});
    CHECK(!e.error);
    std::string data;
    ReadFileText(JoinPath(root, "src/main.cpp"), data);
    CHECK(data.find("return 1;") != std::string::npos);
    auto missing = run("edit_file", {{"path", "src/main.cpp"}, {"old_text", "nope"}, {"new_text", "x"}});
    CHECK(missing.error);
    // A file in another encoding reads back as UTF-8.
    WriteFileText(JoinPath(root, "latin1.txt"), "caf\xE9\n");
    auto latin = run("read_file", {{"path", "latin1.txt"}});
    CHECK(!latin.error);
    CHECK(IsValidUtf8(latin.output));
    auto find = run("find_files", {{"pattern", "*.cpp"}});
    CHECK(find.output.find("src/main.cpp") != std::string::npos);
    auto search = run("search_files", {{"pattern", "return \\d"}});
    CHECK(search.output.find("src/main.cpp:2:") != std::string::npos);
    auto list = run("list_directory", {{"path", "."}, {"recursive", true}});
    CHECK(list.output.find("src/") != std::string::npos);
    auto escape = run("read_file", {{"path", "../outside.txt"}});
    CHECK(escape.error);
    auto escape2 = run("write_file", {{"path", "../../evil.txt"}, {"content", "x"}});
    CHECK(escape2.error);
    auto cmd = run("run_command", {{"command", "echo fastchat-ok"}});
    CHECK(!cmd.error);
    CHECK(cmd.output.find("fastchat-ok") != std::string::npos);
    auto fail = run("run_command", {{"command", "exit 3"}});
    CHECK(fail.error);
    CHECK(fail.output.find("Exit code: 3") != std::string::npos);
    ctx.commandApproval = "deny";
    auto denied = run("run_command", {{"command", "echo no"}});
    CHECK(denied.error);
    ctx.commandApproval = "ask";
    ctx.approveCommand = [](const std::string&) { return false; };
    auto declined = run("run_command", {{"command", "echo no"}});
    CHECK(declined.error);
}

static ProviderConfig MockProvider(const std::string& base, const std::string& kind, const std::string& path) {
    ProviderConfig c;
    c.id = "mock-" + kind;
    c.kind = kind;
    c.name = "Mock " + kind;
    c.baseUrl = base + path;
    c.apiKey = "test";
    return c;
}

// A ChatRunner driven to the end, with its UI calls run on this thread.
struct TestListener : ChatListener {
    std::string text, reasoning;
    std::vector<Message> messages;
    std::vector<std::string> tools;
    bool finished = false;
    Outcome outcome = Outcome::Failed;
    std::string error;
    void OnReasoningDelta(const std::string& t) override { reasoning += t; }
    void OnTextDelta(const std::string& t) override { text += t; }
    void OnToolCallStarted(const std::string&) override {}
    void OnMessage(Message& m) override { messages.push_back(m); }
    void OnToolRunning(const ToolCall&, const std::string& d) override { tools.push_back(d); }
    void OnApproveCommand(const std::string& what, bool, std::function<void(bool)> answer) override {
        approvals.push_back(what);
        answer(approve);
    }
    std::vector<std::string> approvals;
    bool approve = true;
    // Questions with choices: what was asked, and how the "user" answers.
    std::vector<AgentQuestion> asked;
    bool answerQuestions = true;
    std::vector<std::string> questionAnswers;
    void OnAskQuestions(const std::vector<AgentQuestion>& q, std::function<void(bool, std::vector<std::string>)> answer) override {
        asked = q;
        answer(answerQuestions, questionAnswers);
    }
    // Plans to approve (Claude Code's plan mode), and the permission modes reported.
    std::vector<std::string> plans;
    PlanDecision planDecision;
    void OnApprovePlan(const std::string& plan, std::function<void(PlanDecision)> answer) override {
        plans.push_back(plan);
        answer(planDecision);
    }
    std::vector<std::string> modes;
    void OnAgentModeChanged(const std::string& mode) override { modes.push_back(mode); }
    bool Said(const std::string& content) const {
        for (const auto& m : messages) {
            if (m.content == content) return true;
        }
        return false;
    }
    std::vector<std::pair<std::string, std::string>> problems;
    std::vector<std::string> statuses;
    int delivered = 0;
    std::vector<ActivityEvent> activities;
    void OnActivity(const ActivityEvent& e) override { activities.push_back(e); }
    void OnProblem(const std::string& e, const std::string& d) override { problems.emplace_back(e, d); }
    void OnStatus(const std::string& s) override { statuses.push_back(s); }
    void OnQueuedDelivered(Message& m) override {
        delivered++;
        OnMessage(m);
    }
    void OnFinished(Outcome o, const std::string& e) override {
        finished = true;
        outcome = o;
        error = e;
    }
};

static TestListener RunTurn(const ProviderConfig& provider, const std::string& model, bool tools, const std::string& root) {
    std::mutex mutex;
    std::deque<std::function<void()>> queue;
    auto runner = std::make_shared<ChatRunner>([&](std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        queue.push_back(std::move(fn));
    });
    TestListener listener;
    runner->SetListener(&listener);
    ChatTurn turn;
    turn.provider = provider;
    turn.request.model = model;
    Message user;
    user.role = Role::User;
    user.content = "Hello";
    turn.request.messages.push_back(user);
    turn.tools = tools;
    turn.toolContext.root = root;
    turn.toolContext.commandApproval = "auto";
    runner->Start(turn);
    for (int i = 0; i < 3000 && !listener.finished; i++) {
        std::deque<std::function<void()>> work;
        {
            std::lock_guard<std::mutex> lock(mutex);
            work.swap(queue);
        }
        for (auto& fn : work) fn();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    runner->SetListener(nullptr);
    return listener;
}

static void TestProvider(const std::string& base, const std::string& kind, const std::string& path, const std::string& model,
                         const std::string& root) {
    std::cout << "  " << kind << "\n";
    ProviderConfig config = MockProvider(base, kind, path);
    auto provider = CreateProvider(config);

    std::vector<ModelInfo> models;
    std::string error;
    CHECK(provider->ListModels(models, error, nullptr));
    CHECK(!models.empty());
    if (!error.empty()) std::cerr << "    list error: " << error << "\n";
    AppProviderCache().SetModels(config.id, models);

    // Plain streamed answer
    TestListener plain = RunTurn(config, model, false, root);
    CHECK(plain.finished);
    CHECK(plain.outcome == ChatListener::Outcome::Done);
    if (!plain.error.empty()) std::cerr << "    error: " << plain.error << "\n";
    CHECK_EQ(plain.text, std::string("Hello world. This is the second sentence."));
    CHECK_EQ(plain.messages.size(), size_t{1});
    if (!plain.messages.empty()) {
        CHECK_EQ(plain.messages[0].content, plain.text);
        CHECK(plain.messages[0].usage.HasTokens());
    }

    // A tool loop: list_directory, then the answer
    TestListener loop = RunTurn(config, model, true, root);
    CHECK(loop.finished);
    CHECK(loop.outcome == ChatListener::Outcome::Done);
    if (!loop.error.empty()) std::cerr << "    loop error: " << loop.error << "\n";
    CHECK_EQ(loop.messages.size(), size_t{3});  // call, result, answer
    if (loop.messages.size() == 3) {
        CHECK_EQ(loop.messages[0].toolCalls.size(), size_t{1});
        CHECK_EQ(loop.messages[0].toolCalls[0].name, std::string("list_directory"));
        CHECK(loop.messages[1].role == Role::Tool);
        CHECK(loop.messages[1].content.find("Contents of") != std::string::npos);
        CHECK_EQ(loop.messages[2].content, std::string("Hello world. This is the second sentence."));
    }
    CHECK_EQ(loop.tools.size(), size_t{1});
}

// Any turn, driven to the end; `afterStart` runs right after it starts (to queue messages).
static TestListener Drive(ChatTurn turn, std::function<void(ChatRunner&)> afterStart = nullptr,
                          std::function<void(TestListener&)> setup = nullptr) {
    std::mutex mutex;
    std::deque<std::function<void()>> queue;
    auto runner = std::make_shared<ChatRunner>([&](std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        queue.push_back(std::move(fn));
    });
    TestListener listener;
    if (setup) setup(listener);
    runner->SetListener(&listener);
    runner->Start(turn);
    if (afterStart) afterStart(*runner);
    for (int i = 0; i < 6000 && !listener.finished; i++) {
        std::deque<std::function<void()>> work;
        {
            std::lock_guard<std::mutex> lock(mutex);
            work.swap(queue);
        }
        for (auto& fn : work) fn();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    runner->SetListener(nullptr);
    return listener;
}

static Message UserMessage(const std::string& text, int64_t id = 0) {
    Message m;
    m.role = Role::User;
    m.content = text;
    m.id = id;
    return m;
}

// Messages sent while it works, retries, error details, compaction.
static void TestQueueRetryCompaction(const std::string& base, const std::string& root) {
    std::cout << "Queue, retries, errors, compaction:\n";
    ProviderConfig mock = MockProvider(base, "openrouter", "/openai");

    // A plain answer, with a message queued meanwhile: answered as the next step.
    ChatTurn chat;
    chat.provider = mock;
    chat.request.model = "mock-model";
    chat.request.messages = {UserMessage("First")};
    TestListener q = Drive(chat, [](ChatRunner& r) { r.Enqueue(UserMessage("And another thing")); });
    CHECK(q.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(q.delivered, 1);
    CHECK_EQ(q.messages.size(), size_t{3});  // answer, the queued message, its answer
    if (q.messages.size() == 3) {
        CHECK(q.messages[0].role == Role::Assistant);
        CHECK(q.messages[1].role == Role::User && q.messages[1].content == "And another thing");
        CHECK(q.messages[2].role == Role::Assistant);
    }
    std::cout << "  queued during a chat: " << q.messages.size() << " messages\n";

    // In a tool loop it goes in after the tool results.
    ChatTurn tools = chat;
    tools.tools = true;
    tools.toolContext.root = root;
    tools.toolContext.commandApproval = "auto";
    TestListener qt = Drive(tools, [](ChatRunner& r) { r.Enqueue(UserMessage("Also check the tests")); });
    CHECK(qt.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(qt.messages.size(), size_t{4});  // call, result, queued message, answer
    bool toolActivity = false;
    for (const auto& e : qt.activities) toolActivity = toolActivity || (e.status == "completed" && e.durationMs >= 0);
    CHECK(toolActivity);
    if (qt.messages.size() == 4) {
        CHECK(qt.messages[1].role == Role::Tool);
        CHECK(qt.messages[2].role == Role::User);
        CHECK(qt.messages[3].role == Role::Assistant && qt.messages[3].toolCalls.empty());
    }

    // Two 503s, then an answer: retried, with the wait reported.
    ChatTurn flaky = chat;
    flaky.provider = MockProvider(base, "openrouter", "/flaky");
    TestListener f = Drive(flaky);
    CHECK(f.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(f.statuses.size(), size_t{2});
    if (!f.statuses.empty()) CHECK(f.statuses[0].find("Trying again") != std::string::npos);
    std::cout << "  retries: " << (f.statuses.empty() ? std::string("none") : f.statuses[0]) << "\n";

    // A failure explains itself.
    ChatTurn bad = chat;
    bad.request.model = "fail";
    TestListener b = Drive(bad);
    CHECK(b.outcome == ChatListener::Outcome::Failed);
    CHECK_EQ(b.problems.size(), size_t{1});
    if (!b.problems.empty()) {
        CHECK(b.problems[0].first.find("HTTP 400") != std::string::npos);
        CHECK(b.problems[0].second.find("HTTP status: 400") != std::string::npos);
        CHECK(b.problems[0].second.find("does not exist") != std::string::npos);
        std::cout << "  error: " << b.problems[0].first << "\n";
    }

    // Compaction on request: a summary note covering everything so far.
    ChatTurn compact = chat;
    Message a1;
    a1.role = Role::Assistant;
    a1.content = "Hi";
    a1.id = 2;
    compact.request.messages = {UserMessage("Hello", 1), a1, UserMessage("Tell me more", 3)};
    compact.compactOnly = true;
    compact.compactThrough = 3;
    TestListener c = Drive(compact);
    CHECK(c.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(c.messages.size(), size_t{1});
    if (c.messages.size() == 1) {
        CHECK(GetNoteKind(c.messages[0]) == NoteKind::Compaction);
        CHECK(c.messages[0].content.find("Summary of the conversation so far") != std::string::npos);
        CHECK_EQ(c.messages[0].providerData["fastchat"].value("through", int64_t{0}), int64_t{3});
        // What gets sent afterwards: the summary, then what came after it.
        std::vector<Message> all = compact.request.messages;
        Message summary = c.messages[0];
        summary.id = 4;
        all.push_back(summary);
        all.push_back(UserMessage("Next", 5));
        Message err = MakeNote(NoteKind::Error, "boom");
        err.id = 6;
        all.push_back(err);
        auto context = ContextMessages(all);
        CHECK_EQ(context.size(), size_t{2});
        if (context.size() == 2) {
            CHECK(context[0].role == Role::System && context[0].providerData.is_null());
            CHECK_EQ(context[1].content, std::string("Next"));
        }
    }
    // Automatic: compact first, then answer the new message.
    ChatTurn first = compact;
    first.compactOnly = false;
    first.compactFirst = true;
    first.compactThrough = 2;
    TestListener cf = Drive(first);
    CHECK(cf.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(cf.messages.size(), size_t{2});  // the summary, the answer
    if (cf.messages.size() == 2) {
        CHECK(GetNoteKind(cf.messages[0]) == NoteKind::Compaction);
        CHECK(cf.messages[1].role == Role::Assistant);
    }
    std::cout << "  compaction: summary of " << (c.messages.empty() ? 0 : c.messages[0].providerData["fastchat"].value("count", 0))
              << " messages\n";
}

// A turn with a coding agent (fake Claude Code / Codex / Freebuff), driven to the end.
static TestListener RunAgentTurn(const ProviderConfig& provider, std::vector<Message> history, const std::string& prompt,
                                 bool tools, bool approve, const std::string& root) {
    std::mutex mutex;
    std::deque<std::function<void()>> queue;
    auto runner = std::make_shared<ChatRunner>([&](std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        queue.push_back(std::move(fn));
    });
    TestListener listener;
    listener.approve = approve;
    runner->SetListener(&listener);
    ChatTurn turn;
    turn.provider = provider;
    turn.request.model = "haiku";
    Message user;
    user.role = Role::User;
    user.content = prompt;
    history.push_back(user);
    turn.request.messages = history;
    turn.tools = tools;
    turn.toolContext.root = root;
    turn.toolContext.commandApproval = "ask";
    runner->Start(turn);
    for (int i = 0; i < 3000 && !listener.finished; i++) {
        std::deque<std::function<void()>> work;
        {
            std::lock_guard<std::mutex> lock(mutex);
            work.swap(queue);
        }
        for (auto& fn : work) fn();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    runner->SetListener(nullptr);
    return listener;
}

// Whether this machine can run a program in a pseudo-terminal at all. A
// restricted session can create the terminal and the child and then lose the
// child before it draws anything (0xC0000142), leaving nothing to read. The
// FreeBuff turns need a terminal that works, so they are reported as not run.
static bool PseudoTerminalWorks() {
#ifdef _WIN32
    std::vector<std::string> argv{"C:\\Windows\\System32\\cmd.exe", "/c", "echo pty-ok"};
#else
    std::vector<std::string> argv{"/bin/sh", "-c", "echo pty-ok"};
#endif
    PseudoTerminal pty;
    std::string error;
    if (!pty.Start(argv, "", {}, 80, 24, error)) return false;
    for (int i = 0; i < 40; i++) {
        std::string out;
        if (pty.Read(out, 50) && out.find("pty-ok") != std::string::npos) return true;
        if (pty.Ended()) break;
    }
    return false;
}

static void TestCodex(const std::string& root) {
    std::cout << "Codex App Server:\n";
    const std::string testsDir = PathToUtf8(fs::path(__FILE__).parent_path());
#ifdef _WIN32
    const std::string codexProgram = JoinPath(testsDir, "fake_codex.cmd");
#else
    const std::string codexProgram = JoinPath(testsDir, "fake_codex.py");
#endif
    ProviderConfig codex;
    codex.id = "cx";
    codex.kind = "codex";
    codex.name = "Codex";
    codex.baseUrl = codexProgram;
    const auto sandboxCheck = CheckCodexSandbox(codex, root, false);
    CHECK(sandboxCheck.needsSetup && sandboxCheck.details.find("needs an update") != std::string::npos);
    const auto sandboxSetup = CheckCodexSandbox(codex, root, true);
    CHECK(!sandboxSetup.needsSetup && sandboxSetup.details.find("setup completed") != std::string::npos);
    {
        auto provider = CreateProvider(codex);
        AccountInfo usage = provider->GetAccountInfo(nullptr);
        CHECK(usage.ok && usage.summary.find("25%") != std::string::npos);
        CHECK(std::any_of(usage.lines.begin(), usage.lines.end(), [](const auto& line) {
            return line.first == "Codex (7 days)" && line.second.find("40%") != std::string::npos;
        }));
        std::string error;
        auto sessions = ListCodexSessions(codex, root, true, error);
        CHECK(error.empty() && sessions.size() == 1 && sessions[0].first == "earlier-thread");
        const std::string preview = PreviewCodexSession(codex, root, "earlier-thread", error);
        CHECK(error.empty() && preview == "You\nEarlier question\n\nCodex\nEarlier answer");
        sessions = ListCodexSessions(codex, root, false, error);
        auto workspaces = ListCodexWorkspaces(codex, error);
        CHECK(error.empty() && workspaces.size() == 2);
        CHECK(workspaces.size() == 2 && workspaces.front().find("saved-workspace") != std::string::npos);
        CHECK(error.empty() && sessions.size() == 2 && sessions[0].first == "earlier-thread");
        CHECK(sessions.size() == 2 && sessions[1].second.find("other-workspace") != std::string::npos);

        ConversationSettings settings;
        settings.codexSourceThread = "earlier-thread";
        CHECK(ConversationSettingsFromJson(ConversationSettingsToJson(settings)).codexSourceThread == "earlier-thread");
        ChatTurn continuation;
        continuation.provider = codex;
        continuation.tools = true;
        continuation.toolContext.root = root;
        continuation.codexSourceThread = settings.codexSourceThread;
        continuation.request.messages = {UserMessage("Continue the earlier work")};
        TestListener fork = Drive(continuation);
        CHECK(fork.outcome == ChatListener::Outcome::Done && fork.text.find("Continued from earlier-thread.") != std::string::npos);
        CHECK(fork.messages.size() == 1 && fork.messages.back().providerData["codex"].value("thread_id", "") == "forked-thread");
        CHECK(AppProviderCache().GetAccount(codex.id, usage) && usage.summary.find("25%") != std::string::npos);
        continuation.codexSourceThread.clear();
        continuation.request.messages = {UserMessage("clarification test")};
        auto answered = Drive(continuation, nullptr, [](TestListener& listener) { listener.questionAnswers = {"Main"}; });
        CHECK(answered.asked.size() == 1 && answered.asked.front().options.size() == 1);
        CHECK(answered.outcome == ChatListener::Outcome::Done && answered.text.find("Got the answer.") != std::string::npos);
        auto declined = Drive(continuation, nullptr, [](TestListener& listener) { listener.answerQuestions = false; });
        CHECK(declined.outcome == ChatListener::Outcome::Done && declined.text.find("No answer.") != std::string::npos);
        continuation.toolContext.commandApproval = "plan";
        continuation.request.messages = {UserMessage("draft a plan")};
        auto planned = Drive(continuation);
        CHECK(planned.outcome == ChatListener::Outcome::Done && planned.Said("1. Inspect the workspace."));
        CHECK(planned.plans == std::vector<std::string>{"1. Inspect the workspace."});
        auto approved = Drive(continuation, nullptr, [](TestListener& listener) { listener.planDecision.start = true; });
        CHECK(approved.outcome == ChatListener::Outcome::Done &&
              approved.text.find("Started the approved plan.") != std::string::npos);
        CHECK(approved.Said("Implement the approved plan."));
        auto revised = Drive(continuation, nullptr, [](TestListener& listener) {
            listener.planDecision.feedback = "Explain the checks first.";
        });
        CHECK(revised.outcome == ChatListener::Outcome::Done && revised.text.find("Kept planning.") != std::string::npos);
    }
    std::cout << "  codex: command and file change\n";
    TestListener cx = RunAgentTurn(codex, {}, "Please run the build", true, true, root);
    if (!cx.error.empty()) std::cerr << "    error: " << cx.error << "\n";
    CHECK(cx.outcome == ChatListener::Outcome::Done);
    CHECK(cx.approvals.size() == 1 && cx.approvals[0].find("dir /b") != std::string::npos);
    {
        ChatTurn automatic;
        automatic.provider = codex;
        automatic.tools = true;
        automatic.toolContext.root = root;
        automatic.toolContext.commandApproval = "auto";
        automatic.request.messages = {UserMessage("Please run the build with file approval")};
        TestListener asked = Drive(automatic, nullptr, [](TestListener& listener) { listener.approve = false; });
        CHECK(asked.outcome == ChatListener::Outcome::Done && asked.approvals.size() == 2);
        CHECK(asked.messages.size() == 5 && asked.messages[1].toolError && asked.messages[3].toolError);
    }
    CHECK_EQ(cx.messages.size(), size_t{5});  // call, output, change call, change, answer
    if (cx.messages.size() == 5) {
        CHECK_EQ(cx.messages[0].toolCalls[0].name, std::string("run_command"));
        CHECK_EQ(cx.messages[0].reasoning, std::string("sandbox=workspace-write +network"));  // network on by default
        CHECK(cx.messages[1].content.find("Exit code: 0") != std::string::npos);
        CHECK(!cx.messages[1].toolError);
        CHECK_EQ(cx.messages[3].reasoning, std::string("Changed main.cpp"));
        CHECK_EQ(cx.messages[4].content, std::string("All done."));
        CHECK_EQ(cx.messages[4].usage.outputTokens, int64_t{20});
        CHECK_EQ(cx.messages[4].providerData["codex"].value("thread_id", ""), std::string("thread-1"));
    }
    std::cout << "  codex: chat and resume\n";
    TestListener cxChat = RunAgentTurn(codex, cx.messages, "Thanks", false, true, root);
    CHECK(cxChat.outcome == ChatListener::Outcome::Done);
    CHECK(cxChat.text.find("Resumed thread-1") != std::string::npos);
    CHECK(cxChat.messages.size() == 1 && cxChat.messages[0].reasoning == "sandbox=read-only");
    {
        TestListener declined = RunAgentTurn(codex, {}, "Please run the build with file approval", true, false, root);
        CHECK(declined.outcome == ChatListener::Outcome::Done);
        CHECK(declined.messages.size() == 5 && declined.messages[1].toolError && declined.messages[3].toolError);
        CHECK(declined.approvals.size() == 2 && declined.approvals[1].find("src/main.cpp") != std::string::npos);
    }

    std::cout << "  codex: folder grants, steering, and interrupt\n";
    {
        const std::string extraFolder = JoinPath(root, "extra writable folder");
        ConversationSettings settings;
        settings.codexWritableFolders = {extraFolder};
        CHECK(ConversationSettingsFromJson(ConversationSettingsToJson(settings)).codexWritableFolders ==
              settings.codexWritableFolders);

        auto provider = CreateProvider(codex);
        AgentTurn turn;
        turn.folder = root;
        turn.tools = true;
        turn.codexWritableFolders = settings.codexWritableFolders;
        turn.request.messages = {UserMessage("request folder")};
        AgentCallbacks callbacks;
        std::string text;
        int requests = 0;
        callbacks.onText = [&](const std::string& delta) { text += delta; };
        callbacks.approvePermission = [&](const std::string& details, bool sessionOption) {
            ++requests;
            CHECK(sessionOption);
            CHECK(details.find(extraFolder) != std::string::npos);
            CHECK(details.find("Need a writable folder") != std::string::npos);
            return PermissionDecision::AllowSession;
        };
        auto result = provider->RunAgent(turn, callbacks, nullptr);
        CHECK(result.ok && text.find("Session granted.") != std::string::npos);
        CHECK(requests == 1);
        if (result.ok) {
            turn.resumeSession = result.providerData["codex"].value("thread_id", "");
            text.clear();
            result = provider->RunAgent(turn, callbacks, nullptr);
            CHECK(result.ok && text.find("Session grant retained.") != std::string::npos);
            CHECK(requests == 1);
        }

        turn.request.messages = {UserMessage("wait for steer")};
        text.clear();
        bool queued = true;
        int delivered = 0;
        callbacks.takeQueued = [&]() {
            if (!queued) return std::vector<Message>();
            queued = false;
            return std::vector<Message>{UserMessage("use the other folder")};
        };
        callbacks.restoreQueued = [&](std::vector<Message>) { queued = true; };
        callbacks.onQueuedDelivered = [&](Message&) { ++delivered; };
        result = provider->RunAgent(turn, callbacks, nullptr);
        CHECK(result.ok && delivered == 1 && !queued);
        CHECK(text.find("Steered: use the other folder") != std::string::npos);

        turn.request.messages = {UserMessage("wait for stop")};
        std::atomic<bool> stop{false};
        callbacks.onReasoning = [&](const std::string&) { stop = true; };
        result = provider->RunAgent(turn, callbacks, &stop);
        CHECK(result.cancelled);
        callbacks.onReasoning = {};
        turn.request.messages = {UserMessage("request folder")};
        text.clear();
        CHECK(provider->RunAgent(turn, callbacks, nullptr).ok);
        CHECK(text.find("Session grant retained.") != std::string::npos);

        turn.codexWritableFolders.clear();
        text.clear();
        callbacks.approvePermission = [&](const std::string& details, bool) {
            CHECK(details.find(extraFolder) == std::string::npos);
            return PermissionDecision::AllowOnce;
        };
        CHECK(provider->RunAgent(turn, callbacks, nullptr).ok);
        CHECK(text.find("Turn only.") != std::string::npos);
    }
    {
        ChatTurn late;
        late.provider = codex;
        late.request.messages = {UserMessage("wait for steer and reject steer")};
        TestListener fallback = Drive(late, [](ChatRunner& runner) { runner.Enqueue(UserMessage("Try next turn")); });
        CHECK(fallback.outcome == ChatListener::Outcome::Done);
        CHECK(fallback.delivered == 1 && fallback.messages.size() == 3);
    }
    // The network turned off in the provider's settings.
    {
        ProviderConfig offline = codex;
        offline.extra["network"] = false;
        CHECK(!CodexNetworkAccess(offline) && CodexNetworkAccess(codex));
        TestListener cxOff = RunAgentTurn(offline, {}, "Please run the build", true, true, root);
        CHECK(!cxOff.messages.empty() && cxOff.messages[0].reasoning == "sandbox=workspace-write");
    }

    // Images go to Codex as files (and are cleaned up); a PDF is only named.
    std::cout << "  codex: attachments\n";
    {
        ChatTurn cxFiles;
        cxFiles.provider = codex;
        Message asked = UserMessage("What is this?");
        AttachToMessage(asked, {{"chart.png", "image/png", "PNG"}, {"report.pdf", "application/pdf", "%PDF"}});
        cxFiles.request.messages = {asked};
        TestListener cf = Drive(cxFiles);
        CHECK(cf.outcome == ChatListener::Outcome::Done);
        CHECK(cf.text.find("Images: image1.png 3 bytes.") != std::string::npos);
        CHECK(cf.text.find("A PDF was named.") != std::string::npos);
        bool leftOver = false;
        std::error_code ec;
        for (fs::directory_iterator d(PathFromUtf8(JoinPath(GetDataDir(), "agent-images")), ec), end; !ec && d != end; d.increment(ec)) {
            leftOver = true;
        }
        CHECK(!leftOver);
    }
}

static void TestAgents(const std::string& root) {
    std::string testsDir = PathToUtf8(fs::path(__FILE__).parent_path());
#ifdef _WIN32
    std::string claudeProgram = JoinPath(testsDir, "fake_claude.cmd");
    std::string freebuffProgram = JoinPath(testsDir, "fake_freebuff.cmd");
#else
    std::string claudeProgram = JoinPath(testsDir, "fake_claude.py");
    std::string freebuffProgram = JoinPath(testsDir, "fake_freebuff.py");
#endif
    ProviderConfig claude;
    claude.id = "cc";
    claude.kind = "claude_code";
    claude.name = "Claude Code";
    claude.baseUrl = claudeProgram;

    std::cout << "  claude code: chat\n";
    TestListener chat = RunAgentTurn(claude, {}, "Hello there", false, true, root);
    if (!chat.error.empty()) std::cerr << "    error: " << chat.error << "\n";
    CHECK(chat.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(Trim(chat.text), std::string("Hello from fake Claude."));
    CHECK_EQ(chat.messages.size(), size_t{1});
    if (chat.messages.size() == 1) {
        CHECK_EQ(chat.messages[0].content, std::string("Hello from fake Claude."));
        CHECK(std::abs(chat.messages[0].usage.cost - 0.0125) < 1e-9);
        CHECK_EQ(chat.messages[0].usage.inputTokens, int64_t{153});
        CHECK_EQ(chat.messages[0].providerData["claude_code"].value("session_id", ""), std::string("sess-1"));
        CHECK_EQ(chat.messages[0].providerId, std::string("cc"));
    }
    AccountInfo account;
    CHECK(AppProviderCache().GetAccount("cc", account));
    CHECK_EQ(account.summary, std::string("Plan 25% used (seven day)"));

    std::cout << "  claude code: resume\n";
    TestListener resumed = RunAgentTurn(claude, chat.messages, "And again", false, true, root);
    CHECK(resumed.outcome == ChatListener::Outcome::Done);
    CHECK(resumed.text.find("Resumed sess-1") != std::string::npos);
    // Claude Code's total_cost_usd carries the session's earlier runs; each
    // reply costs only what its own run added, and keeps the running total.
    if (!chat.messages.empty()) {
        CHECK(std::abs(chat.messages[0].providerData["claude_code"].value("total_cost", -1.0) - 0.0125) < 1e-9);
    }
    CHECK(!resumed.messages.empty());
    if (!resumed.messages.empty()) {
        CHECK(std::abs(resumed.messages.back().usage.cost - 0.0125) < 1e-9);
        CHECK(std::abs(resumed.messages.back().providerData["claude_code"].value("total_cost", -1.0) - 0.025) < 1e-9);
    }

    std::cout << "  claude code: approved write\n";
    TestListener write = RunAgentTurn(claude, {}, "Please write a file", true, true, root);
    if (!write.error.empty()) std::cerr << "    error: " << write.error << "\n";
    CHECK(write.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(write.approvals.size(), size_t{1});
    if (!write.approvals.empty()) CHECK_EQ(write.approvals[0], std::string("Write notes.txt"));
    CHECK_EQ(write.messages.size(), size_t{3});  // the call, its result, the answer
    if (write.messages.size() == 3) {
        CHECK_EQ(write.messages[0].toolCalls.size(), size_t{1});
        CHECK_EQ(write.messages[0].reasoning, std::string("I will write it."));
        CHECK(write.messages[1].role == Role::Tool);
        CHECK(!write.messages[1].toolError);
        CHECK_EQ(write.messages[1].toolName, std::string("Write"));
        CHECK_EQ(write.messages[2].content, std::string("Done."));
    }
    CHECK_EQ(write.tools.size(), size_t{1});

    std::cout << "  claude code: declined write\n";
    TestListener declined = RunAgentTurn(claude, {}, "Please write a file", true, false, root);
    CHECK(declined.messages.size() == 3 && declined.messages[1].toolError);
    CHECK(declined.messages.size() == 3 && declined.messages[2].content == "You declined.");

    std::cout << "  claude code: command\n";
    TestListener run = RunAgentTurn(claude, {}, "Please run something", true, true, root);
    CHECK(run.approvals.empty());
    CHECK_EQ(run.messages.size(), size_t{3});
    if (run.messages.size() == 3) {
        CHECK_EQ(run.messages[1].content, std::string("hi"));
        CHECK_EQ(run.messages[1].reasoning, std::string("Run: echo hi"));
        CHECK_EQ(run.messages[2].content, std::string("It printed hi."));
    }
    for (const auto& m : run.messages) CHECK(m.content.find("SUBAGENT") == std::string::npos);

    TestCodex(root);

    // Freebuff's models come out of its own catalog, read from the program.
    {
        std::cout << "  freebuff: model catalog\n";
        ProviderConfig catalog;
        catalog.id = "fb-catalog";
        catalog.kind = "freebuff";
        catalog.name = "Freebuff";
        catalog.baseUrl = freebuffProgram;
        auto provider = CreateProvider(catalog);
        std::vector<ModelInfo> models;
        std::string listError;
        CHECK(provider->ListModels(models, listError, nullptr));
        CHECK_EQ(models.size(), size_t{2});
        if (models.size() == 2) {
            CHECK_EQ(models[0].id, std::string("fake/alpha"));
            CHECK_EQ(models[1].id, std::string("fake/beta"));
        }
    }

    // Freebuff has no headless mode: it runs in a pseudo-terminal, which a
    // restricted or sandboxed session cannot host at all.
    if (!PseudoTerminalWorks()) {
        std::cout << "  freebuff: no working pseudo-terminal here; its turns were not run\n";
    } else {
        ProviderConfig freebuff;
        freebuff.id = "fb";
        freebuff.kind = "freebuff";
        freebuff.name = "Freebuff";
        freebuff.baseUrl = freebuffProgram;
        std::cout << "  freebuff: command and file change\n";
        TestListener fb = RunAgentTurn(freebuff, {}, "Please run the build", true, true, root);
        if (!fb.error.empty()) std::cerr << "    error: " << fb.error << "\n";
        CHECK(fb.outcome == ChatListener::Outcome::Done);
        CHECK_EQ(fb.messages.size(), size_t{5});  // call, output, change call, change, answer
        if (fb.messages.size() == 5) {
            CHECK_EQ(fb.messages[0].toolCalls[0].name, std::string("run_command"));
            CHECK(fb.messages[1].content.find("Exit code: 0") != std::string::npos);
            CHECK(!fb.messages[1].toolError);
            CHECK_EQ(fb.messages[3].reasoning, std::string("Changed main.cpp"));
            CHECK_EQ(fb.messages[3].toolName, std::string("apply_patch"));
            CHECK_EQ(fb.messages[4].content, std::string("All done."));
            CHECK_EQ(fb.messages[4].providerData["freebuff"].value("session_id", ""), std::string("fb-1"));
        }
        std::cout << "  freebuff: chat and resume\n";
        // In the same folder: Freebuff only resumes a chat in its own project.
        TestListener fbChat = RunAgentTurn(freebuff, fb.messages, "Thanks", true, true, root);
        if (!fbChat.error.empty()) std::cerr << "    error: " << fbChat.error << "\n";
        CHECK(fbChat.outcome == ChatListener::Outcome::Done);
        CHECK_EQ(fbChat.messages.size(), size_t{1});
        if (fbChat.messages.size() == 1) CHECK(fbChat.messages[0].content.find("Resumed fb-1") != std::string::npos);

        // Attachments are saved where Freebuff can read them, and named (a PDF
        // is only named: Freebuff cannot read one).
        std::cout << "  freebuff: attachments\n";
        {
            ChatTurn fbFiles;
            fbFiles.provider = freebuff;
            Message asked = UserMessage("What is this?");
            AttachToMessage(asked, {{"chart.png", "image/png", "PNG"}, {"report.pdf", "application/pdf", "%PDF"}});
            fbFiles.request.messages = {asked};
            TestListener ff = Drive(fbFiles);
            if (!ff.error.empty()) std::cerr << "    error: " << ff.error << "\n";
            CHECK(ff.outcome == ChatListener::Outcome::Done);
            // Freebuff's answer comes from its saved chat, as a message rather than streamed text.
            std::string answer = ff.messages.empty() ? std::string() : ff.messages.back().content;
            CHECK(answer.find("Images: image1.png 3 bytes.") != std::string::npos);
            CHECK(answer.find("A PDF was named.") != std::string::npos);
        }
    }

    std::cout << "  claude code: message sent while it works\n";
    ChatTurn live;
    live.provider = claude;
    live.request.model = "haiku";
    live.request.messages = {UserMessage("Hello there")};
    TestListener lq = Drive(live, [](ChatRunner& r) { r.Enqueue(UserMessage("One more thing")); });
    CHECK(lq.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(lq.delivered, 1);
    bool gotIt = false;
    for (const auto& m : lq.messages) gotIt = gotIt || m.content == "Got: One more thing";
    CHECK(gotIt);

    // A message sent before the model's answer started streaming, which Claude
    // Code runs as a turn of its own: its approvals still get through (standard
    // input stays open until Claude Code has taken in every message).
    std::cout << "  claude code: approval in a turn of a message sent while it works\n";
    ChatTurn liveTools = live;
    liveTools.tools = true;
    liveTools.toolContext.root = root;
    liveTools.toolContext.commandApproval = "auto";
    TestListener lw = Drive(liveTools, [](ChatRunner& r) { r.Enqueue(UserMessage("Then write it down")); });
    CHECK(lw.outcome == ChatListener::Outcome::Done);
    bool allowed = false;
    for (const auto& m : lw.messages) allowed = allowed || m.content == "Got: Then write it down (allow)";
    CHECK(allowed);

    std::cout << "  claude code: subagent and background shell\n";
    ChatTurn agentTurn = live;
    agentTurn.tools = true;
    agentTurn.toolContext.root = root;
    agentTurn.toolContext.commandApproval = "ask";
    agentTurn.request.messages = {UserMessage("Start an agent and a background ping")};
    TestListener ag = Drive(agentTurn);
    CHECK(ag.outcome == ChatListener::Outcome::Done);
    // Its approval names the subagent asking.
    CHECK_EQ(ag.approvals.size(), size_t{1});
    if (!ag.approvals.empty()) CHECK_EQ(ag.approvals[0], std::string("Agent 'count files' wants to: Run: dir /b"));
    // The subagent's own words stay out of the conversation...
    for (const auto& m : ag.messages) CHECK(m.content.find("SUBAGENT") == std::string::npos);
    // ...and go to its activity, with its start, progress and end.
    bool started = false, progressed = false, ended = false, stepped = false, said = false, shellFile = false, shellDone = false;
    for (const auto& e : ag.activities) {
        if (e.id == "ag1" && e.kind == "agent" && e.status == "running" && e.description == "count files") started = true;
        if (e.id == "ag1" && e.toolUses == 1 && e.progress == "Running dir /b") progressed = true;
        if (e.id == "ag1" && e.status == "completed") ended = true;
        if (e.id == "ag1" && e.line == "Run: dir /b") stepped = true;
        if (e.id == "ag1" && e.line == "Says: SUBAGENT: two files") said = true;
        if (e.id == "bg1" && !e.outputFile.empty() && e.prompt == "ping -n 6 127.0.0.1") shellFile = true;
        if (e.id == "bg1" && e.status == "completed") shellDone = true;
    }
    CHECK(started);
    CHECK(progressed);
    CHECK(ended);
    CHECK(stepped);
    CHECK(said);
    CHECK(shellFile);
    CHECK(shellDone);
    std::cout << "    " << ag.activities.size() << " activity events\n";

    std::cout << "  claude code: /compact\n";
    ChatTurn cc = live;
    cc.request.messages = {UserMessage("/compact")};
    TestListener ccr = Drive(cc);
    CHECK(ccr.outcome == ChatListener::Outcome::Done);
    int notes = 0;
    for (const auto& m : ccr.messages) {
        if (!IsAgentCompactionNote(m)) continue;
        notes++;
        CHECK(m.content.find("31.9K tokens down to 6.9K") != std::string::npos);
        // Claude Code's summary, without its preamble and reminders.
        CHECK_EQ(m.providerData["fastchat"].value("summary", std::string()),
                 std::string("1. Primary Request and Intent:\n   The user said hello."));
    }
    CHECK_EQ(notes, 1);
    // Nothing else of the compaction becomes a message.
    for (const auto& m : ccr.messages) CHECK(m.content.find("This session is being continued") == std::string::npos);
    CHECK(std::find(ccr.statuses.begin(), ccr.statuses.end(), "Compacting the conversation") != ccr.statuses.end());

    // After a /compact (which gets no reply), only the new message is sent, in
    // the same session; not "/compact" again with the new message after it.
    std::cout << "  claude code: a message after /compact\n";
    Message reply;
    reply.id = 2;
    reply.role = Role::Assistant;
    reply.content = "Earlier answer.";
    reply.providerId = claude.id;
    reply.providerData["claude_code"] = {{"session_id", "sess-9"}};
    Message note = MakeNote(NoteKind::Note, "Compacted", {{"agentCompaction", true}});
    std::vector<Message> history = {UserMessage("Hi", 1), reply, UserMessage("/compact", 3), note,
                                    UserMessage("Swallowed by a compaction", 5), note, UserMessage("What next?", 7)};
    CHECK_EQ(ContextMessages(history).size(), size_t{5});        // notes left out for API models
    CHECK_EQ(ContextMessages(history, true).size(), size_t{7});  // kept for coding agents
    // The list starts at the latest compaction; the rest is in the full history.
    std::vector<bool> hidden = BeforeLatestCompaction(history);
    CHECK((hidden == std::vector<bool>{true, true, true, true, true, false, false}));
    // Claude Code compacting by itself keeps the message it is answering.
    Message autoNote = MakeNote(NoteKind::Note, "Claude Code compacted the conversation", {{"agentCompaction", true}, {"trigger", "auto"}});
    std::vector<Message> autoHistory = {UserMessage("Hi", 1), reply, UserMessage("Now this", 3), autoNote};
    CHECK((BeforeLatestCompaction(autoHistory) == std::vector<bool>{true, true, false, false}));
    // FastChat's summary covers the messages up to the one it names.
    Message summaryNote = MakeNote(NoteKind::Compaction, "Summary of the conversation so far: ...", {{"through", 2}});
    std::vector<Message> ownHistory = {UserMessage("Hi", 1), reply, UserMessage("Sent meanwhile", 3), summaryNote,
                                       UserMessage("After", 5)};
    CHECK((BeforeLatestCompaction(ownHistory) == std::vector<bool>{true, true, false, false, false}));
    CHECK((BeforeLatestCompaction({UserMessage("No compaction", 1)}) == std::vector<bool>{false}));
    ChatTurn after = live;
    after.request.messages = ContextMessages(history, true);
    TestListener afterResult = Drive(after);
    CHECK(afterResult.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(afterResult.text, std::string("Hello from fake Claude. Resumed sess-9. "));
    for (const auto& m : afterResult.messages) CHECK(!IsAgentCompactionNote(m));

    // A background task that ends after the reply gets a turn of its own, and
    // its approvals still reach FastChat (standard input stays open for it).
    std::cout << "  claude code: a background task's own turn\n";
    {
        ChatTurn bg = live;
        bg.request.messages = {UserMessage("Start something in the background")};
        TestListener done = Drive(bg);
        CHECK(done.outcome == ChatListener::Outcome::Done);
        bool allowed = false;
        for (const auto& m : done.messages) allowed = allowed || m.content == "Background done (allow).";
        CHECK(allowed);
    }

    // Questions with choices are always put to the user (even with everything
    // allowed), and the answers go back keyed by question.
    std::cout << "  claude code: questions\n";
    {
        ChatTurn ask = live;
        ask.toolContext.commandApproval = "auto";
        ask.request.messages = {UserMessage("Ask me a question")};
        TestListener answered = Drive(ask, nullptr, [](TestListener& l) { l.questionAnswers = {"Green", "Apple, Plum"}; });
        CHECK(answered.outcome == ChatListener::Outcome::Done);
        CHECK_EQ(answered.asked.size(), size_t{2});
        if (answered.asked.size() == 2) {
            CHECK(answered.asked[0].header == "Colour" && answered.asked[0].question == "Favourite colour?" && !answered.asked[0].multiSelect);
            CHECK(answered.asked[0].options.size() == 2 && answered.asked[0].options[1].label == "Green" &&
                  answered.asked[0].options[1].description == "calm");
            CHECK(answered.asked[1].multiSelect && answered.asked[1].options.size() == 2);
        }
        CHECK(answered.approvals.empty());  // a question, not a permission
        CHECK(std::find(answered.tools.begin(), answered.tools.end(), "Ask: Favourite colour? / Which fruits?") != answered.tools.end());
        bool chose = false, resultKept = false;
        for (const auto& m : answered.messages) {
            chose = chose || m.content == "You chose Green and Apple, Plum.";
            resultKept = resultKept || (m.role == Role::Tool && m.content.find("\"Favourite colour?\"=\"Green\"") != std::string::npos);
        }
        CHECK(chose);
        CHECK(resultKept);

        TestListener declined = Drive(ask, nullptr, [](TestListener& l) { l.answerQuestions = false; });
        bool toldNo = false;
        for (const auto& m : declined.messages) toldNo = toldNo || m.content == "You did not answer.";
        CHECK(toldNo);
    }

    // A chat may look things up with Claude Code's own WebSearch and WebFetch
    // (nothing else), allowed without asking; without the web tools, no tools.
    std::cout << "  claude code: a chat's web tools\n";
    {
        ChatTurn chatWeb = live;
        chatWeb.tools = false;
        chatWeb.webTools = true;
        chatWeb.toolContext.commandApproval = "ask";
        chatWeb.request.messages = {UserMessage("LOOKUP the weather")};
        TestListener looked = Drive(chatWeb);
        CHECK(looked.Said("Tools WebSearch,WebFetch; WebSearch allow."));
        CHECK(looked.approvals.empty());
        chatWeb.webTools = false;
        TestListener none = Drive(chatWeb);
        CHECK(!none.messages.empty() && StartsWith(none.messages.back().content, "Tools none;"));
    }

    // Plan mode: the plan is always put to the user (even with everything
    // allowed); approved, Claude Code goes on in the mode chosen, and FastChat
    // hears of it. Kept planning, what the user said goes back.
    std::cout << "  claude code: plan mode\n";
    {
        ChatTurn plan = live;
        plan.tools = true;
        plan.toolContext.root = root;
        plan.toolContext.commandApproval = "auto";
        plan.agentMode = "plan";
        plan.request.messages = {UserMessage("PLANMODE please")};
        TestListener started = Drive(plan, nullptr, [](TestListener& l) {
            l.planDecision.start = true;
            l.planDecision.mode = "acceptEdits";
        });
        CHECK(started.outcome == ChatListener::Outcome::Done);
        CHECK(started.plans.size() == 1 && started.plans[0] == "1. Read the code\n2. Fix the bug");
        CHECK(started.approvals.empty());  // a decision, not a permission
        CHECK(started.modes == std::vector<std::string>{"acceptEdits"});
        CHECK(started.Said("Launched in plan, approved into acceptEdits."));

        TestListener kept = Drive(plan, nullptr, [](TestListener& l) { l.planDecision.feedback = "Add tests too"; });
        CHECK(kept.modes.empty());
        CHECK(kept.Said("Launched in plan, kept planning: The user wants to keep planning. What they said: Add tests too"));
    }

    // The mode changes at once when the user picks another while it works;
    // one Claude Code refuses goes back to what it was.
    std::cout << "  claude code: switching modes while it works\n";
    {
        ChatTurn sw = live;
        sw.tools = true;
        sw.toolContext.root = root;
        sw.toolContext.commandApproval = "ask";
        sw.request.messages = {UserMessage("MODESWITCH")};
        TestListener planned = Drive(sw, [](ChatRunner& r) { r.SetAgentMode("plan"); });
        CHECK(planned.Said("Now in plan."));
        CHECK(planned.modes.empty());  // the UI chose it; nothing to report back
        TestListener bypass = Drive(sw, [](ChatRunner& r) { r.SetAgentMode("bypassPermissions"); });
        CHECK(bypass.Said("Now in bypassPermissions."));  // launched able to
        TestListener refused = Drive(sw, [](ChatRunner& r) { r.SetAgentMode("sideways"); });
        CHECK(refused.Said("Refused sideways."));
        CHECK(refused.modes == std::vector<std::string>{"default"});  // back to the launch mode
        bool told = false;
        for (const auto& st : refused.statuses) told = told || st.find("invalid_mode") != std::string::npos;
        CHECK(told);
    }

    // Attached images and PDFs go to Claude Code as content blocks, in the
    // first message and in ones sent while it works.
    std::cout << "  claude code: attachments\n";
    ChatTurn withFiles = live;
    Message asked = UserMessage("What are these?");
    AttachToMessage(asked, {{"chart.png", "image/png", "PNG"}, {"report.pdf", "application/pdf", "%PDF"}});
    withFiles.request.messages = {asked};
    TestListener wf = Drive(withFiles, [](ChatRunner& r) {
        Message more = UserMessage("And this");
        AttachToMessage(more, {{"photo.jpg", "image/jpeg", "JPG"}});
        r.Enqueue(more);
    });
    CHECK(wf.outcome == ChatListener::Outcome::Done);
    bool sawBoth = false, sawQueued = false;
    for (const auto& m : wf.messages) {
        sawBoth = sawBoth || m.content == "Saw image image/png and document application/pdf with: What are these?";
        sawQueued = sawQueued || m.content == "Got: And this with image image/jpeg";
    }
    CHECK(sawBoth);
    CHECK(sawQueued);

}

// A screenshot in a tool result reaches each API where it wants it (the mock
// answers "I see the image." only then).
static void TestImageRequests(const std::string& base) {
    std::cout << "Screenshots in requests:\n";
    struct Case {
        const char* kind;
        const char* path;
        const char* model;
    };
    for (const Case& c : {Case{"openrouter", "/openai", "mock-model"}, Case{"openai", "/openai", "gpt-6.1-mock"},
                          Case{"anthropic", "/anthropic", "claude-opus-5-5"},
                          Case{"gemini", "/gemini", "gemini-mock"}, Case{"ollama", "/ollama", "mock:latest"}}) {
        ProviderConfig config = MockProvider(base, c.kind, c.path);
        ChatRequest request;
        request.model = c.model;
        Message user;
        user.role = Role::User;
        user.content = "What is on screen?";
        Message call;
        call.role = Role::Assistant;
        call.toolCalls.push_back({"call_9", "look", "{}"});
        Message result;
        result.role = Role::Tool;
        result.toolCallId = "call_9";
        result.toolName = "look";
        result.content = "Window: Notepad";
        result.images.push_back({"image/jpeg", Base64Encode("not really a jpeg")});
        request.messages = {user, call, result};
        ChatResult r = CreateProvider(config)->Chat(request, StreamCallbacks(), nullptr);
        if (!r.ok) std::cerr << "    " << c.kind << " error: " << r.error << "\n";
        CHECK_EQ(r.text, std::string("I see the image."));
        std::cout << "  " << c.kind << ": " << r.text << "\n";

        // What the user attached: an image and a PDF, each as this API takes them.
        Message attached;
        attached.role = Role::User;
        attached.content = "What are these?";
        AttachToMessage(attached, {{"chart.png", "image/png", "\x89PNG\r\n\x1a\nfake"}, {"report.pdf", "application/pdf", "%PDF-1.4 fake"}});
        ChatRequest withFiles;
        withFiles.model = c.model;
        withFiles.messages = {attached};
        ChatResult a = CreateProvider(config)->Chat(withFiles, StreamCallbacks(), nullptr);
        if (!a.ok) std::cerr << "    " << c.kind << " error: " << a.error << "\n";
        CHECK_EQ(a.text, std::string("I see the attachments."));
        std::cout << "  " << c.kind << " attachments: " << a.text << "\n";
    }
#ifdef _WIN32
    // A whole computer use turn: the model looks (the real accessibility tree
    // and a real screenshot, sent only to the local mock), sees the image, answers.
    {
        std::mutex mutex;
        std::deque<std::function<void()>> queue;
        auto runner = std::make_shared<ChatRunner>([&](std::function<void()> fn) {
            std::lock_guard<std::mutex> lock(mutex);
            queue.push_back(std::move(fn));
        });
        TestListener listener;
        runner->SetListener(&listener);
        ChatTurn turn;
        turn.provider = MockProvider(base, "openrouter", "/openai");
        turn.request.model = "mock-model";
        Message user;
        user.role = Role::User;
        user.content = "What is on my screen?";
        turn.request.messages.push_back(user);
        turn.computer = true;
        turn.vision = true;
        turn.toolContext.commandApproval = "ask";
        runner->Start(turn);
        for (int i = 0; i < 3000 && !listener.finished; i++) {
            std::deque<std::function<void()>> work;
            {
                std::lock_guard<std::mutex> lock(mutex);
                work.swap(queue);
            }
            for (auto& fn : work) fn();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        runner->SetListener(nullptr);
        if (!listener.error.empty()) std::cerr << "    computer use error: " << listener.error << "\n";
        CHECK(listener.outcome == ChatListener::Outcome::Done);
        CHECK_EQ(listener.messages.size(), size_t{3});
        if (listener.messages.size() == 3) {
            CHECK_EQ(listener.messages[0].toolCalls[0].name, std::string("look"));
            CHECK_EQ(listener.messages[1].images.size(), size_t{1});
            CHECK(listener.messages[1].content.find("Window:") != std::string::npos);
            CHECK_EQ(listener.messages[2].content, std::string("I see the image."));
            std::cout << "  computer use turn: " << listener.messages[1].reasoning << "\n";
        }
        CHECK(listener.approvals.empty());  // looking never asks
    }
#endif
    // Only the latest screenshots are sent.
    std::vector<Message> history(4);
    for (auto& m : history) {
        m.role = Role::Tool;
        m.images.push_back({"image/jpeg", "x"});
    }
    Message attached;  // the user's own image, older than all of them, stays
    attached.images.push_back({"image/png", "y", "photo.png"});
    history.insert(history.begin(), attached);
    LimitImages(history, 2);
    CHECK(!history[0].images.empty());
    CHECK(history[1].images.empty() && history[2].images.empty());
    CHECK(!history[3].images.empty() && !history[4].images.empty());
    CHECK(history[1].content.find("left out") != std::string::npos);
}

#ifdef _WIN32
#include <windows.h>

// The desktop layer against a small window of our own, through accessibility
// only (no keystrokes or clicks reach the real desktop).
static std::atomic<bool> g_buttonPressed{false};

static LRESULT CALLBACK TestWindowProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_COMMAND && LOWORD(w) == 101 && HIWORD(w) == BN_CLICKED) g_buttonPressed = true;
    if (msg == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, msg, w, l);
}

static void TestDesktop() {
    std::cout << "Desktop (computer use):\n";
    std::atomic<HWND> window{nullptr};
    std::atomic<HWND> edit{nullptr};
    std::thread ui([&]() {
        WNDCLASSW wc{};
        wc.lpfnWndProc = TestWindowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FastChatTestWindow";
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        RegisterClassW(&wc);
        HWND h = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"FastChat test window", WS_OVERLAPPEDWINDOW, 0, 0,
                                 360, 160, nullptr, nullptr, wc.hInstance, nullptr);
        HWND e = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 10, 200, 24, h,
                                 reinterpret_cast<HMENU>(100), wc.hInstance, nullptr);
        CreateWindowExW(0, L"BUTTON", L"Press me", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, 50, 100, 30, h,
                        reinterpret_cast<HMENU>(101), wc.hInstance, nullptr);
        ShowWindow(h, SW_SHOWNOACTIVATE);
        edit = e;
        window = h;
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    });
    while (!window) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    {
        auto desktop = Desktop::Create();
        CHECK(desktop != nullptr);
        desktop->SetTargetHandle(window.load());
        std::string tree = desktop->Tree(200);
        CHECK(tree.find("FastChat test window") != std::string::npos);
        // Find the numbers of the edit and the button.
        int editId = 0, buttonId = 0;
        for (const auto& line : SplitLines(tree)) {
            size_t open = line.find('['), close = line.find(']');
            if (open == std::string::npos || close == std::string::npos) continue;
            int id = std::stoi(line.substr(open + 1, close - open - 1));
            if (line.find("] edit") != std::string::npos && !editId) editId = id;
            if (line.find("button \"Press me\"") != std::string::npos) buttonId = id;
        }
        CHECK(editId > 0);
        CHECK(buttonId > 0);
        std::string message;
        CHECK(desktop->SetText(editId, "hello from FastChat", message));
        wchar_t text[64] = L"";
        GetWindowTextW(edit.load(), text, 64);
        CHECK(std::wstring(text) == L"hello from FastChat");
        CHECK(desktop->Invoke(buttonId, message));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(g_buttonPressed.load());
        CHECK_EQ(desktop->ElementDescription(buttonId), std::string("Press me button"));
        int x = 0, y = 0;
        CHECK(desktop->ElementPoint(buttonId, x, y));
        Screenshot shot;
        std::string error;
        CHECK(desktop->Capture(shot, error));
        CHECK(shot.width > 0 && shot.width <= 1280 && shot.height <= 800);
        std::string jpeg = Base64Decode(shot.base64);
        CHECK(jpeg.size() > 1000 && static_cast<unsigned char>(jpeg[0]) == 0xFF && static_cast<unsigned char>(jpeg[1]) == 0xD8);
        std::cout << "  tree: " << SplitLines(tree).size() << " lines; screenshot " << shot.width << " x " << shot.height << ", "
                  << FormatBytes(jpeg.size()) << "\n";

        // The tools: looking is free; acting asks, and a "no" stops it.
        ComputerContext ctx;
        ctx.desktop = desktop.get();
        ctx.vision = true;
        std::vector<std::string> asked;
        bool allow = false;
        ctx.approve = [&](const std::string& what) {
            asked.push_back(what);
            return allow;
        };
        ToolOutcome look = RunComputerTool({"1", "look", "{}"}, ctx);
        CHECK(!look.error);
        CHECK_EQ(look.images.size(), size_t{1});
        CHECK(asked.empty());
        g_buttonPressed = false;
        ToolOutcome no = RunComputerTool({"2", "invoke", JsonDump({{"element", buttonId}})}, ctx);
        CHECK(no.error);
        CHECK(!g_buttonPressed.load());
        CHECK_EQ(asked.size(), size_t{1});
        if (!asked.empty()) CHECK_EQ(asked[0], std::string("Press Press me button"));
        allow = true;
        ToolOutcome yes = RunComputerTool({"3", "invoke", JsonDump({{"element", buttonId}})}, ctx);
        CHECK(!yes.error);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(g_buttonPressed.load());
        ctx.approval = "deny";
        ToolOutcome denied = RunComputerTool({"4", "set_text", JsonDump({{"element", editId}, {"text", "x"}})}, ctx);
        CHECK(denied.error);
        CHECK(IsComputerTool("press_keys") && !IsComputerTool("read_file"));

        // Real keystrokes, only when asked: they take the foreground for a moment.
        // The desktop refuses to type unless the test window is really in front.
        if (const char* input = std::getenv("FASTCHAT_TEST_INPUT"); input && *input) {
            std::string msg;
            desktop->SetText(editId, "", msg);
            desktop->FocusElement(editId, msg);
            if (desktop->TypeText("abc", msg)) {
                CHECK(desktop->PressKeys("shift+home", msg));
                CHECK(desktop->TypeText("Hi there", msg));
                CHECK(desktop->PressKeys("ctrl+a ctrl+c", msg));
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                wchar_t typed[64] = L"";
                GetWindowTextW(edit.load(), typed, 64);
                CHECK(std::wstring(typed) == L"Hi there");
                g_buttonPressed = false;
                int bx = 0, by = 0;
                desktop->ElementPoint(buttonId, bx, by);
                CHECK(desktop->Click(bx, by, "left", 1, msg));
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                CHECK(g_buttonPressed.load());
                std::cout << "  keyboard and mouse: typed, selected, clicked\n";
            } else {
                std::cout << "  keyboard and mouse: skipped (" << msg << ")\n";
            }
        }
    }
    PostMessageW(window.load(), WM_CLOSE, 0, 0);
    ui.join();
}
#endif

#if defined(__linux__)
// The Linux desktop layer against a small GTK window (tests/desktop_window.py),
// through accessibility only: no keystrokes or clicks reach the real desktop
// unless FASTCHAT_TEST_INPUT is set. Without an X11 session it says why.
static void TestDesktopLinux() {
    std::cout << "Desktop (computer use):\n";
    auto desktop = Desktop::Create();
    CHECK(desktop != nullptr);
    if (!desktop) return;
    std::string why = desktop->Unavailable();
    if (!why.empty()) {
        std::cout << "  not available here: " << why << "\n";
        return;
    }
    std::string python = FindProgram("python3");
    if (python.empty()) {
        std::cout << "  no python3, so no test window\n";
        return;
    }
    std::string script = JoinPath(PathToUtf8(fs::path(__FILE__).parent_path()), "desktop_window.py");
    ChildProcess window;
    std::string error;
    CHECK(window.Start({python, script}, "", {}, error));
    std::string line;
    unsigned long xid = 0;
    for (int i = 0; i < 50 && !xid; i++) {
        if (window.ReadLine(line, 200) == ChildProcess::Read::Line && StartsWith(line, "xid ")) xid = std::stoul(line.substr(4));
    }
    if (!xid) {
        std::cout << "  the test window did not open (no PyGObject?): " << OneLine(window.Stderr(), 200) << "\n";
        window.Kill();
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    auto pressed = [&]() {
        bool got = false;
        for (int i = 0; i < 10 && !got; i++) {
            got = window.ReadLine(line, 100) == ChildProcess::Read::Line && line == "pressed";
        }
        return got;
    };
    auto fieldText = [&]() {
        window.Write("text?\n");
        for (int i = 0; i < 20; i++) {
            if (window.ReadLine(line, 100) == ChildProcess::Read::Line && StartsWith(line, "text ")) return line.substr(5);
        }
        return std::string("(no answer)");
    };

    desktop->SetTargetHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(xid)));
    CHECK(desktop->TargetDescription().find("FastChat test window") != std::string::npos);
    CHECK(desktop->ListWindows().find("FastChat test window") != std::string::npos);
    std::string tree = desktop->Tree(200);
    if (std::getenv("FASTCHAT_TEST_SHOW_TREE")) std::cout << tree;
    CHECK(tree.find("FastChat test window") != std::string::npos);
    int editId = 0, buttonId = 0;
    for (const auto& l : SplitLines(tree)) {
        size_t open = l.find('['), close = l.find(']');
        if (open == std::string::npos || close == std::string::npos) continue;
        int id = std::stoi(l.substr(open + 1, close - open - 1));
        if (l.find("] edit") != std::string::npos && !editId) editId = id;
        if (l.find("button \"Press me\"") != std::string::npos) buttonId = id;
    }
    CHECK(editId > 0);
    CHECK(buttonId > 0);
    std::string message;
    CHECK(desktop->SetText(editId, "hello from FastChat", message));
    CHECK_EQ(fieldText(), std::string("hello from FastChat"));
    CHECK(desktop->Invoke(buttonId, message));
    CHECK(pressed());
    CHECK_EQ(desktop->ElementDescription(buttonId), std::string("Press me button"));
    int x = 0, y = 0;
    CHECK(desktop->ElementPoint(buttonId, x, y));
    CHECK(!desktop->Invoke(9999, message));
    CHECK(message.find("no element") != std::string::npos);
    Screenshot shot;
    CHECK(desktop->Capture(shot, error));
    CHECK(shot.width > 0 && shot.width <= 1280 && shot.height <= 800);
    std::string jpeg = Base64Decode(shot.base64);
    CHECK(jpeg.size() > 1000 && static_cast<unsigned char>(jpeg[0]) == 0xFF && static_cast<unsigned char>(jpeg[1]) == 0xD8);
    std::cout << "  tree: " << SplitLines(tree).size() << " lines; screenshot " << shot.width << " x " << shot.height << ", "
              << FormatBytes(jpeg.size()) << "\n";

    // The tools: looking is free; acting asks, and a "no" stops it.
    ComputerContext ctx;
    ctx.desktop = desktop.get();
    ctx.vision = true;
    std::vector<std::string> asked;
    bool allow = false;
    ctx.approve = [&](const std::string& what) {
        asked.push_back(what);
        return allow;
    };
    ToolOutcome look = RunComputerTool({"1", "look", "{}"}, ctx);
    CHECK(!look.error);
    CHECK_EQ(look.images.size(), size_t{1});
    CHECK(asked.empty());
    ToolOutcome no = RunComputerTool({"2", "invoke", JsonDump({{"element", buttonId}})}, ctx);
    CHECK(no.error);
    CHECK(!pressed());
    CHECK_EQ(asked.size(), size_t{1});
    if (!asked.empty()) CHECK_EQ(asked[0], std::string("Press Press me button"));
    allow = true;
    ToolOutcome yes = RunComputerTool({"3", "invoke", JsonDump({{"element", buttonId}})}, ctx);
    CHECK(!yes.error);
    CHECK(pressed());
    ctx.approval = "deny";
    ToolOutcome denied = RunComputerTool({"4", "set_text", JsonDump({{"element", editId}, {"text", "x"}})}, ctx);
    CHECK(denied.error);

    // Real keystrokes and a click, only when asked: they take the focus for a moment.
    if (const char* input = std::getenv("FASTCHAT_TEST_INPUT"); input && *input) {
        std::string msg;
        desktop->SetText(editId, "", msg);
        desktop->FocusElement(editId, msg);
        if (desktop->TypeText("abc", msg)) {
            CHECK(desktop->PressKeys("ctrl+a", msg));
            CHECK(desktop->TypeText("Hi there, caf\xC3\xA9 \xE2\x82\xAC", msg));  // an accented letter and the euro sign
            CHECK_EQ(fieldText(), std::string("Hi there, caf\xC3\xA9 \xE2\x82\xAC"));
            int bx = 0, by = 0;
            desktop->ElementPoint(buttonId, bx, by);
            CHECK(desktop->Click(bx, by, "left", 1, msg));
            CHECK(pressed());
            std::cout << "  keyboard and mouse: typed, selected, clicked\n";
        } else {
            std::cout << "  keyboard and mouse: skipped (" << msg << ")\n";
        }
    }
    window.Write("quit\n");
    if (window.Wait(3000) < 0) window.Kill();
}
#endif

#ifdef __APPLE__
// The Mac desktop layer, without touching the screen: it can be made, measures
// the display, lists windows, and refuses unknown elements. Reading other apps
// needs the Accessibility permission for whatever runs the tests (Terminal...);
// without it, it says so instead.
static void TestDesktopMac() {
    std::cout << "Desktop (computer use):\n";
    auto desktop = Desktop::Create();
    CHECK(desktop != nullptr);
    if (!desktop) return;
    std::string screen = desktop->ScreenDescription();
    CHECK(screen.find(" x ") != std::string::npos);
    std::string why = desktop->Unavailable();
    if (!why.empty()) {
        CHECK(why.find("Accessibility") != std::string::npos);
        std::cout << "  screen " << screen << "; no Accessibility permission, so only that\n";
        return;
    }
    std::string windows = desktop->ListWindows();
    CHECK(!windows.empty());
    CHECK(windows.find("FastChat test") == std::string::npos);
    std::string tree = desktop->Tree(150);
    CHECK(!tree.empty());
    if (std::getenv("FASTCHAT_TEST_SHOW_TREE")) std::cout << tree;
    std::string message;
    CHECK(!desktop->Invoke(9999, message));
    CHECK(message.find("no element") != std::string::npos);
    ComputerContext ctx;
    ctx.desktop = desktop.get();
    ctx.approval = "deny";
    ToolOutcome denied = RunComputerTool({"1", "press_keys", JsonDump({{"keys", "cmd+s"}})}, ctx);
    CHECK(denied.error);
    std::cout << "  screen " << screen << "; " << SplitLines(windows).size() << " windows; tree of "
              << desktop->TargetDescription() << ": " << SplitLines(tree).size() << " lines\n";

    // Real keystrokes, only when asked: a new TextEdit document comes to the
    // front, is typed in, and is closed without saving.
    if (const char* input = std::getenv("FASTCHAT_TEST_INPUT"); input && *input) {
        RunShellCommand("osascript -e 'tell application \"TextEdit\" to activate' "
                        "-e 'tell application \"TextEdit\" to make new document'",
                        "", 15000, 4096, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        auto d = Desktop::Create();
        std::string look = d->Tree(200);
        if (std::getenv("FASTCHAT_TEST_SHOW_TREE")) std::cout << look;
        CHECK(look.find("(TextEdit)") != std::string::npos);
        CHECK(look.find("Menu bar:") != std::string::npos);
        int area = 0;
        for (const auto& line : SplitLines(look)) {
            size_t open = line.find('['), close = line.find(']');
            if (open != std::string::npos && close != std::string::npos && line.find("] text entry area") != std::string::npos) {
                area = std::stoi(line.substr(open + 1, close - open - 1));
                break;
            }
        }
        CHECK(area > 0);
        std::string msg;
        CHECK(d->SetText(area, "set through accessibility", msg));
        CHECK(d->ElementDescription(area).find("text entry area") != std::string::npos);
        CHECK(d->FocusElement(area, msg));
        CHECK(d->PressKeys("cmd+a", msg));
        CHECK(d->TypeText("Hi there\nsecond line", msg));
        CHECK(d->PressKeys("shift+up", msg));
        std::string focus = d->FocusedDescription();
        CHECK(focus.find("Hi there\nsecond line") != std::string::npos || focus.find("Hi there") != std::string::npos);
        int x = 0, y = 0;
        CHECK(d->ElementPoint(area, x, y));
        CHECK(d->Click(x, y, "left", 1, msg));
        Screenshot shot;
        std::string error;
        bool captured = d->Capture(shot, error);
        if (captured) {
            std::string jpeg = Base64Decode(shot.base64);
            CHECK(jpeg.size() > 1000 && static_cast<unsigned char>(jpeg[0]) == 0xFF);
        }
        std::cout << "  keyboard and mouse in TextEdit: " << focus << "; screenshot: "
                  << (captured ? std::to_string(shot.width) + " x " + std::to_string(shot.height) : error) << "\n";
        RunShellCommand("osascript -e 'tell application \"TextEdit\" to close front document saving no'", "", 15000, 4096,
                        nullptr);
    }
}
#endif

// Sound packs in the (test) data folder: lookup, variants, and what wins.
static void TestSoundPacks() {
    std::string packs = UserSoundPacksFolder();
    CHECK(StartsWith(packs, GetDataDir()));
    std::string pack = JoinPath(packs, "Test Pack");
    fs::create_directories(PathFromUtf8(pack));
    for (const char* name : {"tool_call.wav", "tool_call-edit.wav", "tool_call-command-git.wav",
                             "tool_call-command-git-commit.WAV", "response_complete.ogg", "notes.txt"}) {
        WriteFileText(JoinPath(pack, name), "");
    }
    ForgetSoundPackFiles();
    bool listed = false;
    for (const auto& p : ListSoundPacks()) listed = listed || p.name == "Test Pack";
    CHECK(listed);
    CHECK_EQ(FindSoundPackFolder("test pack"), pack);
    CHECK(FindSoundPackFolder("No such pack").empty());
    CHECK(FindSoundPackFolder("").empty());

    CHECK_EQ(ToolKind("Bash"), std::string("command"));
    CHECK_EQ(ToolKind("edit_file"), std::string("edit"));
    CHECK_EQ(ToolKind("MultiEdit"), std::string("edit"));
    CHECK_EQ(ToolKind("Glob"), std::string("list"));
    CHECK_EQ(ToolKind("mcp__github__search"), std::string("mcp"));
    CHECK_EQ(ToolKind("click"), std::string());

    auto words = [](const std::string& c) {
        std::string out;
        for (const auto& w : CommandWords(c)) out += (out.empty() ? "" : " ") + w;
        return out;
    };
    CHECK_EQ(words("git commit -m \"a && b\""), std::string("git commit"));
    CHECK_EQ(words("cd /d C:\\src && \"C:\\Program Files\\Python\\python.exe\" -m pytest"), std::string("python m"));
    CHECK_EQ(words("git -C C:\\stuff\\FastChat commit -m x"), std::string("git commit"));
    CHECK_EQ(words("git --no-pager -c core.pager=less log"), std::string("git log"));
    CHECK_EQ(words("Set-Location C:\\x; git status --short"), std::string("git status"));
    CHECK_EQ(words("set FOO=1 & build.bat release"), std::string("build release"));
    CHECK_EQ(words("FOO=1 make -j4"), std::string("make j4"));
    CHECK_EQ(words("git"), std::string("git"));
    CHECK_EQ(words("npm run build 2>&1 | tail -5"), std::string("npm run"));
    CHECK_EQ(words("python script.py"), std::string("python"));
    CHECK_EQ(words("cd src"), std::string());

    std::vector<std::string> v = ToolSoundVariants("Bash", "git commit -m x");
    CHECK(v.size() == 4 && v[0] == "command-git-commit" && v[1] == "command-git" && v[2] == "bash" && v[3] == "command");
    v = ToolSoundVariants("run_command", "dir");
    CHECK(v.size() == 3 && v[0] == "command-dir" && v[1] == "run_command" && v[2] == "command");
    v = ToolSoundVariants("edit", "");
    CHECK(v.size() == 1 && v[0] == "edit");

    // The most specific sound the pack has; the plain one; none (the tone).
    EventConfig c;
    auto file = [&](EventId id, const std::string& tool, const std::string& command) {
        std::string f = EventSoundFile(id, c, "Test Pack", ToolSoundVariants(tool, command));
        return PathToUtf8(PathFromUtf8(f).filename());
    };
    CHECK_EQ(file(EventId::ToolCall, "Bash", "git commit -m x"), std::string("tool_call-command-git-commit.WAV"));
    CHECK_EQ(file(EventId::ToolCall, "run_command", "cd x && git push"), std::string("tool_call-command-git.wav"));
    CHECK_EQ(file(EventId::ToolCall, "edit_file", ""), std::string("tool_call-edit.wav"));
    CHECK_EQ(file(EventId::ToolCall, "read_file", ""), std::string("tool_call.wav"));
    CHECK_EQ(file(EventId::ResponseComplete, "", ""), std::string("response_complete.ogg"));
    CHECK(EventSoundFile(EventId::MessageSent, c, "Test Pack").empty());
    CHECK(EventSoundFile(EventId::ToolCall, c, "").empty());
    CHECK(PackHasEventSound(pack, "tool_call"));
    CHECK(!PackHasEventSound(pack, "tool_result"));
    // A file chosen for the event beats the pack.
    c.soundFile = "C:\\mine.wav";
    CHECK_EQ(EventSoundFile(EventId::ToolCall, c, "Test Pack"), std::string("C:\\mine.wav"));

    // A conversation's own pack, "" for none, or the global one.
    AppSettings().sounds.pack = "Test Pack";
    ConversationSettings s;
    CHECK_EQ(ResolveSoundPack(&s), std::string("Test Pack"));
    s.soundPack = std::string();
    ConversationSettings back = ConversationSettingsFromJson(ConversationSettingsToJson(s));
    CHECK(back.soundPack.has_value() && back.soundPack->empty());
    CHECK(ResolveSoundPack(&back).empty());
    CHECK(!ConversationSettingsFromJson(ConversationSettingsToJson(ConversationSettings())).soundPack.has_value());
    AppSettings().sounds.pack.clear();
    CHECK(EventFromKey("tool_failed") == EventId::ToolFailed);
}

// A zip with these files (name -> content), compressed.
static void WriteZip(const std::string& path, const std::vector<std::pair<std::string, std::string>>& files) {
    mz_zip_archive zip{};
    CHECK(mz_zip_writer_init_heap(&zip, 0, 0));
    for (const auto& [name, content] : files) {
        CHECK(mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(), MZ_DEFAULT_COMPRESSION));
    }
    void* data = nullptr;
    size_t size = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&zip, &data, &size));
    CHECK(WriteFileText(path, std::string(static_cast<const char*>(data), size)));
    mz_free(data);  // the finished archive is ours to free
    mz_zip_writer_end(&zip);
}

static void TestSoundPackImport(const std::string& dir) {
    std::cout << "Sound pack import:\n";
    std::string packs = UserSoundPacksFolder();

    // Sounds in one folder: the pack takes the folder's name; paths are dropped.
    std::string zip1 = JoinPath(dir, "download.zip");
    WriteZip(zip1, {{"My Pack/response_complete.wav", "RIFF1"},
                    {"My Pack/tools/tool_call-edit.ogg", "OggS"},
                    {"My Pack/readme.txt", "not a sound"},
                    {"__MACOSX/My Pack/._response_complete.wav", "fork"}});
    CHECK_EQ(SoundPackNameForZip(zip1), std::string("My Pack"));
    SoundPackImport r = ImportSoundPackZip(zip1, SoundPackNameForZip(zip1));
    CHECK(r.ok);
    CHECK_EQ(r.sounds, 2);
    std::string folder = JoinPath(packs, "My Pack");
    CHECK_EQ(r.folder, folder);
    CHECK(fs::exists(PathFromUtf8(JoinPath(folder, "response_complete.wav"))));
    CHECK(fs::exists(PathFromUtf8(JoinPath(folder, "tool_call-edit.ogg"))));
    CHECK(!fs::exists(PathFromUtf8(JoinPath(folder, "readme.txt"))));
    CHECK(!fs::exists(PathFromUtf8(JoinPath(folder, "._response_complete.wav"))));
    std::string text;
    CHECK(ReadFileText(JoinPath(folder, "response_complete.wav"), text) && text == "RIFF1");
    CHECK_EQ(FindSoundPackFolder("My Pack"), folder);  // found straight away

    // Sounds at the top: the zip's name. A path climbing out stays inside the pack.
    std::string zip2 = JoinPath(dir, "Workshop.zip");
    WriteZip(zip2, {{"message_sent.wav", "a"}, {"../escaped.wav", "b"}});
    CHECK_EQ(SoundPackNameForZip(zip2), std::string("Workshop"));
    r = ImportSoundPackZip(zip2, "Workshop");
    CHECK(r.ok && r.sounds == 2);
    CHECK(fs::exists(PathFromUtf8(JoinPath(JoinPath(packs, "Workshop"), "escaped.wav"))));
    CHECK(!fs::exists(PathFromUtf8(JoinPath(packs, "escaped.wav"))));

    // Importing again replaces the pack: files the new zip lacks are gone.
    WriteZip(zip2, {{"compacted.wav", "c"}});
    r = ImportSoundPackZip(zip2, "Workshop");
    CHECK(r.ok && r.sounds == 1);
    CHECK(!fs::exists(PathFromUtf8(JoinPath(JoinPath(packs, "Workshop"), "message_sent.wav"))));
    CHECK(fs::exists(PathFromUtf8(JoinPath(JoinPath(packs, "Workshop"), "compacted.wav"))));

    // No sounds, or not a zip: an error, and the pack already there is kept.
    std::string zip3 = JoinPath(dir, "empty.zip");
    WriteZip(zip3, {{"notes.txt", "x"}});
    r = ImportSoundPackZip(zip3, "Workshop");
    CHECK(!r.ok && !r.error.empty());
    CHECK(fs::exists(PathFromUtf8(JoinPath(JoinPath(packs, "Workshop"), "compacted.wav"))));
    std::string notZip = JoinPath(dir, "not-a.zip");
    WriteFileText(notZip, "plain text");
    r = ImportSoundPackZip(notZip, "Workshop");
    CHECK(!r.ok);
    CHECK(fs::exists(PathFromUtf8(JoinPath(JoinPath(packs, "Workshop"), "compacted.wav"))));
    // The unpacking folder never shows as a pack.
    for (const auto& p : ListSoundPacks()) CHECK(!StartsWith(p.name, "."));

    // A real pack's zip, when asked for (unpacked into the test data folder).
    if (const char* real = std::getenv("FASTCHAT_TEST_PACK_ZIP"); real && *real) {
        std::string name = SoundPackNameForZip(real);
        SoundPackImport ri = ImportSoundPackZip(real, name.empty() ? std::string("Real") : name);
        if (!ri.ok) std::cerr << "    error: " << ri.error << "\n";
        CHECK(ri.ok && ri.sounds > 0);
        std::cout << "  " << real << ": pack " << name << ", " << ri.sounds << " sounds\n";
    }
}

// The updater: reading the latest release, where it may install, and the script
// that puts a new build in place.
static void TestUpdater(const std::string& dir) {
    std::cout << "Updater:\n";
    std::string commit = BuildCommit();
    std::cout << "  this build: " << (commit.empty() ? "(outside git)" : commit) << "\n";
    CHECK(commit.empty() || commit.size() == 7);

    json release = {{"tag_name", "latest"},
                    {"target_commitish", "0123456789abcdef0123456789abcdef01234567"},
                    {"body", "Built from 0123456789abcdef0123456789abcdef01234567: Attach files."},
                    {"assets",
                     {{{"name", "FastChat.zip"}, {"browser_download_url", "https://example.com/FastChat.zip"}},
                      {{"name", "FastChat-mac.zip"}, {"browser_download_url", "https://example.com/FastChat-mac.zip"}}}}};
    UpdateInfo u = ReadLatestRelease(release.dump(), "abcdef1", "FastChat.zip");
    CHECK(u.error.empty() && u.available);
    CHECK_EQ(u.commit, std::string("0123456"));
    CHECK_EQ(u.downloadUrl, std::string("https://example.com/FastChat.zip"));
    CHECK(u.notes.find("Attach files.") != std::string::npos);
    CHECK_EQ(ReadLatestRelease(release.dump(), "abcdef1", "FastChat-mac.zip").downloadUrl, std::string("https://example.com/FastChat-mac.zip"));
    CHECK(!ReadLatestRelease(release.dump(), "0123456", "FastChat.zip").available);  // already this build
    CHECK(!ReadLatestRelease(release.dump(), "", "FastChat.zip").available);         // made outside git
    CHECK(!ReadLatestRelease(release.dump(), "abcdef1", "FastChat-linux.zip").error.empty());  // nothing for it
    json byText = release;
    byText["target_commitish"] = "master";  // the commit then comes from the text
    byText["body"] = "Automated build of master (fedcba9876543210).";
    CHECK_EQ(ReadLatestRelease(byText.dump(), "abcdef1", "FastChat.zip").commit, std::string("fedcba9"));
    CHECK(!ReadLatestRelease("not json", "abcdef1", "FastChat.zip").error.empty());

    // Never over a source folder (a build of one's own), nor where it cannot write.
    std::string source = JoinPath(dir, "update-source");
    fs::create_directories(PathFromUtf8(source));
    WriteFileText(JoinPath(source, "CMakeLists.txt"), "project(x)");
    CHECK(UpdateBlocker(source).find("source folder") != std::string::npos);
    std::string plain = JoinPath(dir, "update-plain");
    fs::create_directories(PathFromUtf8(plain));
    CHECK(UpdateBlocker(plain).empty());
    CHECK(!UpdateBlocker(JoinPath(dir, "no-such-folder")).empty());

    // The real thing, when asked for: GitHub's latest build of FastChat.
    if (const char* real = std::getenv("FASTCHAT_REAL_UPDATE"); real && *real) {
        UpdateInfo latest = CheckForUpdate();
        if (!latest.error.empty()) std::cerr << "    error: " << latest.error << "\n";
        CHECK(latest.error.empty() && !latest.downloadUrl.empty());
        std::cout << "  GitHub's latest build: " << latest.commit << (latest.available ? ", newer than this one" : ", this one")
                  << "; package " << latest.downloadUrl << "\n";
    }

    std::string mac = MacUpdateScript(42, "/tmp/FastChat-mac.zip", "/tmp/x", "/Applications/Fast Chat's.app");
    CHECK(mac.find("kill -0 42") != std::string::npos);
    CHECK(mac.find("ditto -x -k '/tmp/FastChat-mac.zip' '/tmp/x'") != std::string::npos);
    CHECK(mac.find("open '/Applications/Fast Chat'\\''s.app'") != std::string::npos);  // quoted for the shell

#if defined(__linux__)
    // The Linux update for real (without starting FastChat at the end): the
    // package is unpacked, its FastChat folder's files replace FastChat's, the
    // program stays runnable, and what the package lacks stays.
    {
        std::string root = JoinPath(dir, "update-run-linux");
        std::string app = JoinPath(root, "app folder's copy");
        fs::create_directories(PathFromUtf8(app));
        WriteFileText(JoinPath(app, "FastChat"), "old program");
        WriteFileText(JoinPath(app, "README.md"), "old readme");
        WriteFileText(JoinPath(app, "portable.txt"), "stays");
        std::string zip = JoinPath(root, "FastChat-linux.zip");
        WriteZip(zip, {{"FastChat/FastChat", "new program"}, {"FastChat/README.md", "new readme"},
                       {"../escaped.txt", "no"}});
        std::string extract = JoinPath(root, "extract");
        std::string error;
        CHECK(ExtractUpdate(zip, extract, error));
        CHECK(!fs::exists(PathFromUtf8(JoinPath(root, "escaped.txt"))));
        std::string script = LinuxUpdateScript(999999, extract, app);  // no such process: no wait
        CHECK(script.find("nohup ./FastChat") != std::string::npos);
        std::string withoutStart;
        for (const auto& line : SplitLines(script)) {
            if (line.find("nohup") == std::string::npos) withoutStart += line + "\n";
        }
        std::string sh = JoinPath(root, "update.sh");
        WriteFileText(sh, withoutStart);
        ProcessResult run = RunShellCommand("sh '" + sh + "'", root, 60000, 100000, nullptr);
        CHECK(run.started && !run.timedOut);
        std::string text;
        CHECK(ReadFileText(JoinPath(app, "FastChat"), text) && text == "new program");
        CHECK(ReadFileText(JoinPath(app, "README.md"), text) && text == "new readme");
        CHECK(ReadFileText(JoinPath(app, "portable.txt"), text) && text == "stays");
        CHECK((fs::status(PathFromUtf8(JoinPath(app, "FastChat"))).permissions() & fs::perms::owner_exec) != fs::perms::none);
        CHECK(!fs::exists(PathFromUtf8(extract)));
        CHECK(!fs::exists(PathFromUtf8(sh)));  // it deletes itself
        std::string bad = JoinPath(root, "bad.zip");
        WriteZip(bad, {{"something/else.txt", "x"}});
        CHECK(!ExtractUpdate(bad, extract, error));
        std::cout << "  linux update: unpacked, replaced, kept the rest\n";
    }
#endif

#ifdef _WIN32
    // The Windows script for real (without starting FastChat at the end): the
    // package's FastChat folder replaces the files, and what it lacks stays.
    // Twice: unzipping with Expand-Archive, then as if that failed (tar does it).
    for (bool expandArchive : {true, false}) {
        std::string root = JoinPath(dir, expandArchive ? "update-run" : "update-run-tar");
        std::string app = JoinPath(root, "app folder's copy");
        fs::create_directories(PathFromUtf8(app));
        WriteFileText(JoinPath(app, "FastChat.exe"), "old exe");
        WriteFileText(JoinPath(app, "README.md"), "old readme");
        WriteFileText(JoinPath(app, "portable.txt"), "stays");
        std::string zip = JoinPath(root, "FastChat.zip");
        WriteZip(zip, {{"FastChat/FastChat.exe", "new exe"}, {"FastChat/README.md", "new readme"}});
        std::string script = WindowsUpdateScript(999999, zip, JoinPath(root, "extract"), app);  // no such process: no wait
        CHECK(script.find("start \"\" \"" + app + "\\FastChat.exe\"") != std::string::npos);
        CHECK(script.find("if %PSMAJOR% GEQ 5 ") != std::string::npos);
        if (!expandArchive) script = ReplaceAll(script, "if %PSMAJOR% GEQ 5 ", "if %PSMAJOR% GEQ 99 ");
        std::string withoutStart;
        for (const auto& line : SplitLines(script)) {
            if (!StartsWith(line, "start ")) withoutStart += line + "\n";
        }
        std::string bat = JoinPath(root, "update.bat");
        WriteFileText(bat, withoutStart);
        ProcessResult run = RunShellCommand("\"" + bat + "\"", root, 120000, 100000, nullptr);
        CHECK(run.started && !run.timedOut);
        std::string text, exe;
        bool replaced = ReadFileText(JoinPath(app, "FastChat.exe"), exe) && exe == "new exe";
        if (!replaced) std::cerr << "    script output (" << (expandArchive ? "Expand-Archive" : "tar") << "): " << run.output << "\n";
        CHECK(replaced);
        CHECK(ReadFileText(JoinPath(app, "README.md"), text) && text == "new readme");
        CHECK(ReadFileText(JoinPath(app, "portable.txt"), text) && text == "stays");
        CHECK(!fs::exists(PathFromUtf8(JoinPath(root, "extract"))));
        CHECK(!fs::exists(PathFromUtf8(zip)));
        CHECK(!fs::exists(PathFromUtf8(bat)));  // it deletes itself
    }
#endif
}

// Files attached to a message: what they are, what is refused, where they go.
// OpenAI's Responses API: what goes in, and what comes back as it streams and whole.
static void TestOpenAIResponses(const std::string& base, const std::string& root) {
    std::cout << "  openai (Responses API)\n";
    ProviderConfig config = MockProvider(base, "openai", "/openai");
    TestListener loop = RunTurn(config, "gpt-6.1-mock", true, root);
    CHECK(loop.outcome == ChatListener::Outcome::Done);
    if (!loop.error.empty()) std::cerr << "    error: " << loop.error << "\n";
    CHECK(loop.reasoning.find("Let me think.") != std::string::npos);  // the reasoning summary
    if (loop.messages.size() == 3) {
        const Message& call = loop.messages[0];
        CHECK(call.toolCalls.size() == 1 && call.toolCalls[0].id == "call_r1" && call.toolCalls[0].arguments == "{\"path\": \".\"}");
        CHECK_EQ(call.reasoning, std::string("Let me think."));
        json kept = call.providerData["openai"]["reasoning"];
        CHECK(kept.is_array() && kept.size() == 1 && kept[0].value("encrypted_content", "") == "enc123");
        CHECK_EQ(loop.messages[2].usage.cachedInputTokens, int64_t{40});
        CHECK_EQ(loop.messages[2].usage.reasoningTokens, int64_t{5});
    }
    // Not streamed: the whole response at once.
    ChatRequest once;
    once.model = "gpt-6.1-mock";
    once.stream = false;
    once.messages = {UserMessage("Hi")};
    ChatResult whole = CreateProvider(config)->Chat(once, StreamCallbacks(), nullptr);
    if (!whole.ok) std::cerr << "    error: " << whole.error << "\n";
    CHECK(whole.ok && whole.text == "Whole answer." && whole.reasoning == "Briefly.");
    CHECK_EQ(whole.usage.inputTokens, int64_t{7});
    ChatResult bad = QuickChat(config, "fail", "x", nullptr);
    CHECK(!bad.ok && bad.error.find("Model fail does not exist") != std::string::npos);
}

// Searching the web, reading pages and the time, for chats (and code).
static void TestWebTools(const std::string& base, const std::string& root) {
    std::cout << "Web tools:\n";
    std::string page = "<html><head><title>T &amp; t</title><script>alert(1)</script></head><body><h2>Head</h2>"
                       "<p>One&nbsp;two &#x263A; &#9731;</p><ul><li>a</li><li>b</li></ul><table><tr><td>x</td><td>y</td></tr></table>"
                       "<!-- hidden --><style>.c{}</style><p>End</p></body></html>";
    std::string text = HtmlToText(page);
    CHECK_EQ(text, std::string("Title: T & t\n\nHead\n\nOne two \xE2\x98\xBA \xE2\x98\x83\n\n- a\n- b\n\nx | y |\n\nEnd"));
    std::string ddg = "<a class=\"result__a\" href=\"https://duckduckgo.com/y.js?ad=1\">Ad</a>"
                      "<a rel=\"nofollow\" class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fa.example%2Fx%3Fy%3D1&amp;rut=z\">"
                      "A <b>title</b></a><a class=\"result__snippet\" href=\"#\">The <b>snippet</b> &amp; more</a>"
                      "<a class=\"result__a\" href=\"https://b.example/\">B</a>";
    std::vector<SearchResult> found = ParseSearchResults(ddg);
    CHECK_EQ(found.size(), size_t{2});
    if (found.size() == 2) {
        CHECK(found[0].title == "A title" && found[0].url == "https://a.example/x?y=1" && found[0].snippet == "The snippet & more");
        CHECK(found[1].url == "https://b.example/" && found[1].snippet.empty());
    }
    CHECK(IsWebTool("web_search") && IsWebTool("fetch_page") && IsWebTool("current_time") && !IsWebTool("read_file"));
    ToolOutcome time = RunWebTool({"t1", "current_time", "{}"}, nullptr);
    CHECK(!time.error && StartsWith(time.output, "It is "));
    ToolOutcome read = RunWebTool({"t2", "fetch_page", JsonDump(json{{"url", base + "/page"}})}, nullptr);
    CHECK(!read.error && read.output.find("Title: Mock page") != std::string::npos &&
          read.output.find("- Monday: 12\xC2\xB0" "C") != std::string::npos && read.output.find("var x") == std::string::npos);
    CHECK_EQ(DescribeToolCall({"t3", "web_search", "{\"query\":\"cats\"}"}), std::string("Search the web for cats"));
    // The real thing, when asked for: DuckDuckGo and a real page.
    if (const char* real = std::getenv("FASTCHAT_REAL_WEB"); real && *real) {
        ToolOutcome s = RunWebTool({"r1", "web_search", "{\"query\":\"weather in London\"}"}, nullptr);
        std::cout << "  real search: " << s.summary << "\n" << OneLine(s.output, 400) << "\n";
        CHECK(!s.error && s.output.find("https://") != std::string::npos);
        ToolOutcome p = RunWebTool({"r2", "fetch_page", "{\"url\":\"https://example.com\"}"}, nullptr);
        std::cout << "  real page: " << OneLine(p.output, 300) << "\n";
        CHECK(!p.error && p.output.find("Example Domain") != std::string::npos);
    }

    // A chat that searches: the model asks, FastChat searches (the mock's
    // stand-in for DuckDuckGo), the model answers from the results.
#ifdef _WIN32
    _putenv_s("FASTCHAT_SEARCH_URL", (base + "/search").c_str());
#else
    setenv("FASTCHAT_SEARCH_URL", (base + "/search").c_str(), 1);
#endif
    ChatTurn chat;
    chat.provider = MockProvider(base, "openrouter", "/openai");
    chat.request.model = "mock-model";
    chat.request.messages = {UserMessage("What is the weather in London?")};
    chat.webTools = true;
    TestListener l = Drive(chat);
    if (!l.error.empty()) std::cerr << "    error: " << l.error << "\n";
    CHECK(l.outcome == ChatListener::Outcome::Done);
    CHECK_EQ(l.messages.size(), size_t{3});
    if (l.messages.size() == 3) {
        CHECK(l.messages[0].toolCalls.size() == 1 && l.messages[0].toolCalls[0].name == "web_search");
        const std::string& results = l.messages[1].content;
        CHECK(results.find("1. London & weather\n   https://weather.example/london?days=3\n   Rain later, 12\xC2\xB0" "C, about weather in London.") != std::string::npos);
        CHECK(results.find("Ad") == std::string::npos);
        CHECK_EQ(l.messages[2].content, std::string("Searched: London & weather"));
    }
    CHECK(l.approvals.empty());  // looking things up asks nothing
    // Without them, a chat has no tools at all.
    chat.webTools = false;
    TestListener plain = Drive(chat);
    CHECK(plain.messages.size() == 1 && plain.messages[0].toolCalls.empty());
#ifdef _WIN32
    _putenv_s("FASTCHAT_SEARCH_URL", "");
#else
    unsetenv("FASTCHAT_SEARCH_URL");
#endif
    (void)root;
}

static void TestAttachments(const std::string& dir) {
    std::cout << "Attachments:\n";
    CHECK_EQ(AttachmentType("a.png", "\x89PNG\r\n\x1a\nrest"), std::string("image/png"));
    CHECK_EQ(AttachmentType("a.jpg", "\xFF\xD8\xFF\xE0rest"), std::string("image/jpeg"));
    CHECK_EQ(AttachmentType("a.gif", "GIF89a..."), std::string("image/gif"));
    CHECK_EQ(AttachmentType("a.webp", std::string("RIFF\x10\0\0\0WEBPVP8 ", 16)), std::string("image/webp"));
    CHECK_EQ(AttachmentType("a.pdf", "%PDF-1.7"), std::string("application/pdf"));
    CHECK_EQ(AttachmentType("notes.md", "# Notes\ncaf\xC3\xA9\n"), std::string("text/plain"));
    // Anything else: text in other encodings, or a file of a type guessed from its name.
    CHECK_EQ(AttachmentType("app.exe", std::string("MZ\x90\0\x03", 5)), std::string("application/vnd.microsoft.portable-executable"));
    CHECK_EQ(AttachmentType("song.mid", std::string("MThd\0\0\0\x06", 8)), std::string("audio/midi"));
    CHECK_EQ(AttachmentType("blob.xyz", std::string("\x01\x02\0\x03", 4)), std::string("application/octet-stream"));
    CHECK_EQ(AttachmentType("latin1.txt", "caf\xE9"), std::string("text/plain"));
    CHECK_EQ(AttachmentType("project.rpp", "<REAPER_PROJECT 0.1 \"7.0\"\n>"), std::string("text/plain"));

    Attachment a;
    std::string error;
    CHECK(!MakeAttachment("big.png", "\x89PNG\r\n\x1a\n" + std::string(kMaxImageBytes, 'x'), a, error));
    CHECK(error.find("big.png") != std::string::npos && error.find("up to") != std::string::npos);
    CHECK(MakeAttachment("bom.txt", "\xEF\xBB\xBFhello", a, error));
    CHECK_EQ(a.data, std::string("hello"));  // the byte order mark is dropped
    CHECK(MakeAttachment("latin1.txt", "caf\xE9 \x93q\x94", a, error) && a.IsText());
    CHECK_EQ(a.data, std::string("caf\xC3\xA9 \xE2\x80\x9Cq\xE2\x80\x9D"));  // Windows-1252 becomes UTF-8
    CHECK(MakeAttachment("wide.txt", std::string("\xFF\xFEh\0i\0\x3D\xD8\x00\xDE", 10), a, error) && a.IsText());
    CHECK_EQ(a.data, std::string("hi\xF0\x9F\x98\x80"));  // UTF-16, a surrogate pair too

    // Other files: saved in a code conversation's folder, or base64 in a chat
    // when small; a large one is refused for a chat.
    Attachment midi;
    CHECK(MakeAttachment("song.mid", std::string("MThd\0\0\0\x06\0\x01", 10), midi, error) && midi.IsOtherFile());
    CHECK_EQ(DescribeAttachment(midi), std::string("song.mid, ") + FormatBytes(10) + " file");
    CHECK(AttachmentProblem(midi, false).empty());
    Attachment huge = midi;
    huge.data = std::string(kMaxInlineFileBytes + 1, '\x01');
    CHECK(!AttachmentProblem(huge, false).empty() && AttachmentProblem(huge, true).empty());
    std::string project = JoinPath(dir, "attach-project");
    fs::create_directories(PathFromUtf8(project));
    Message inFolder;
    inFolder.content = "Fix the tempo";
    AttachToMessage(inFolder, {midi, midi}, project);
    std::string saved;
    CHECK(ReadFileText(JoinPath(JoinPath(project, "fastchat-attachments"), "song.mid"), saved) && saved == midi.data);
    CHECK(fs::exists(PathFromUtf8(JoinPath(JoinPath(project, "fastchat-attachments"), "song (2).mid"))));  // not overwritten
    CHECK(inFolder.content.find("Saved in the project folder as fastchat-attachments/song.mid]") != std::string::npos);
    CHECK(inFolder.content.find("fastchat-attachments/song (2).mid") != std::string::npos && inFolder.images.empty());
    Message inChat;
    AttachToMessage(inChat, {midi});
    CHECK_EQ(inChat.content, "[Attached file: song.mid, " + FormatBytes(10) + ", audio/midi, in base64]\n" + Base64Encode(midi.data) + "\n");

    std::string path = JoinPath(dir, "notes.txt");
    WriteFileText(path, "line one\nline two");
    CHECK(LoadAttachment(path, a, error) && a.name == "notes.txt" && a.IsText());
    CHECK(!LoadAttachment(JoinPath(dir, "missing.txt"), a, error));
    CHECK_EQ(DescribeAttachment(a), std::string("notes.txt, ") + FormatBytes(a.data.size()) + " text file");

    Message m;
    m.content = "Look at these";
    AttachToMessage(m, {{"pic.png", "image/png", "PNG"}, a, {"report.pdf", "application/pdf", "%PDF"}});
    CHECK_EQ(m.content, std::string("Look at these\n\n[Attached file: notes.txt]\nline one\nline two"));
    CHECK_EQ(m.images.size(), size_t{2});
    if (m.images.size() == 2) {
        CHECK(m.images[0].name == "pic.png" && Base64Decode(m.images[0].base64) == "PNG" && !m.images[0].IsPdf());
        CHECK(m.images[1].IsPdf() && m.images[1].name == "report.pdf");
    }
    CHECK_EQ(AttachmentsSuffix(m), std::string(", with pic.png and report.pdf"));
    Message shot;
    shot.images.push_back({"image/jpeg", "x"});
    CHECK_EQ(AttachmentsSuffix(shot), std::string(", with an image"));  // a screenshot has no name
    CHECK_EQ(AttachmentsSuffix(Message()), std::string());

    // Names stay with them in the database.
    Database db;
    CHECK(db.Open(JoinPath(dir, "attach.db")));
    Conversation c;
    std::vector<Message> one = {m};
    CHECK(db.CreateConversationWithMessages(c, one));
    std::vector<Message> back = db.LoadMessages(c.id);
    CHECK(back.size() == 1 && back[0].images.size() == 2 && back[0].images[1].name == "report.pdf" && back[0].images[1].IsPdf());
    db.Close();
}

static void TestVoLlamaImport(const std::string& dir) {
    std::cout << "VoLlama import:\n";
    ImportedConversation imp;
    std::string error;
    json messages = json::array({
        {{"role", "system"}, {"content", "Be helpful."}},
        {{"role", "user"}, {"content", "hello"}},
        {{"role", "assistant"}, {"content", nullptr}, {"extra", {
            {"reasoning", "Thinking"}, {"tool_calls", json::array({
                {{"id", "call1"}, {"type", "function"}, {"function", {{"name", "read_file"}, {"arguments", "{\"path\":\"x\"}"}}}}
            })}}}},
        {{"role", "tool"}, {"content", "file contents"}, {"extra", {{"tool_call_id", "call1"}, {"name", "read_file"}}}},
        {{"role", "assistant"}, {"content", "Done"}}
    });
    json saved = {{"messages", messages}, {"summary", "Earlier context"}, {"summary_at", 2}};
    std::string path = JoinPath(dir, "VoLlama chat.json");
    CHECK(WriteFileText(path, saved.dump()));
    CHECK(ImportConversationFile(path, imp, error));
    CHECK(error.empty());
    CHECK_EQ(imp.source, std::string("VoLlama"));
    CHECK_EQ(imp.conversation.title, std::string("VoLlama chat"));
    CHECK_EQ(imp.conversation.settings.systemPrompt.value_or(""), std::string("Be helpful."));
    CHECK_EQ(imp.exchanges, 1);
    CHECK_EQ(imp.messages.size(), size_t{6});
    if (imp.messages.size() == 6) {
        CHECK(GetNoteKind(imp.messages[0]) == NoteKind::Note);
        CHECK(imp.messages[1].content.find("Earlier context") != std::string::npos);
        CHECK_EQ(imp.messages[3].reasoning, std::string("Thinking"));
        CHECK_EQ(imp.messages[3].toolCalls.size(), size_t{1});
        if (!imp.messages[3].toolCalls.empty()) {
            CHECK_EQ(imp.messages[3].toolCalls[0].name, std::string("read_file"));
            CHECK_EQ(imp.messages[3].toolCalls[0].arguments, std::string("{\"path\":\"x\"}"));
        }
        CHECK_EQ(imp.messages[4].toolCallId, std::string("call1"));
        CHECK_EQ(imp.messages[4].toolName, std::string("read_file"));
        CHECK_EQ(ContextMessages(imp.messages).size(), size_t{4});
    }
    // Old saves were bare lists, with metadata named additional_kwargs.
    messages[2]["additional_kwargs"] = messages[2]["extra"];
    messages[2].erase("extra");
    CHECK(ImportVoLlamaJson(messages.dump(), "Legacy", imp, error));
    CHECK_EQ(imp.messages.size(), size_t{5});
    if (imp.messages.size() == 5) CHECK_EQ(imp.messages[2].reasoning, std::string("Thinking"));
    CHECK(ImportVoLlamaJson("[]", "Empty", imp, error));
    CHECK_EQ(imp.exchanges, 0);
    CHECK(!imp.conversation.settings.systemPrompt.has_value());  // no system message: the default prompt
    for (const std::string bad : {"{", "{}", "{\"messages\":42}", "[42]",
             "[{\"role\":\"unknown\"}]", "[{\"role\":\"user\",\"content\":[]}]",
             "[{\"role\":\"assistant\",\"extra\":{\"tool_calls\":[{}]}}]"}) {
        CHECK(!ImportVoLlamaJson(bad, "Bad", imp, error));
        CHECK(!error.empty());
        CHECK(imp.messages.empty());
    }
}

// Basilisk conversations (.bskc: a zip with conversation.json and attachments).
static void TestBasiliskImport(const std::string& dir) {
    std::cout << "Basilisk import:\n";
    CHECK_EQ(ParseIsoTime("1970-01-01T00:00:10Z"), int64_t{10});
    CHECK_EQ(ParseIsoTime("1970-01-01T01:00:10+01:00"), int64_t{10});
    CHECK_EQ(ParseIsoTime("1970-01-01T00:00:10.123-00:30"), int64_t{1810});
    std::tm tm{};
    tm.tm_year = 126;
    tm.tm_mon = 10;
    tm.tm_mday = 8;
    tm.tm_hour = 16;
    tm.tm_min = 15;
    tm.tm_sec = 20;
    tm.tm_isdst = -1;
    int64_t local = static_cast<int64_t>(std::mktime(&tm));
    CHECK_EQ(ParseIsoTime("2026-11-08T16:15:20.483556"), local);  // no zone: local time
    CHECK_EQ(ParseIsoTime("not a time"), int64_t{0});

    json model = {{"provider_id", "openrouter"}, {"model_id", "google/gemini-4-argon"}};
    json conv = {
        {"version", 3},
        {"title", nullptr},
        {"systems", {{{"role", "system"}, {"content", "Be brief."}}, {{"role", "system"}, {"content", "Be Taylor."}}}},
        {"messages",
         {{{"request", {{"role", "user"}, {"content", "hello"}, {"attachments", json::array()}, {"citations", nullptr}}},
           {"response", {{"role", "assistant"}, {"content", "hi"}, {"attachments", nullptr}, {"citations", nullptr}}},
           {"system_index", 0}, {"model", model}, {"temperature", 0.7}, {"max_tokens", 0}, {"top_p", 1.0}, {"stream", true},
           {"created_at", "2026-11-08T16:15:20.483556"}, {"updated_at", "2026-11-08T16:15:25.000001"}},
          {{"request",
            {{"role", "user"},
             {"content", "look"},
             {"attachments",
              {{{"location", {{"protocol", "zip"}, {"path", "attachments/pic.png"}, {"storage_options", json::object()}}},
                {"name", "pic.png"}, {"mime_type", "image/png"}, {"description", "a cat"}},
               {{"location", {{"protocol", "zip"}, {"path", "attachments/notes.txt"}, {"storage_options", json::object()}}},
                {"name", "notes.txt"}, {"mime_type", "text/plain"}},
               {{"location", "https://example.com/a.png"}, {"name", "a.png"}, {"mime_type", "image/png"}},
               {{"location", {{"protocol", "zip"}, {"path", "attachments/doc.pdf"}, {"storage_options", json::object()}}},
                {"name", "doc.pdf"}, {"mime_type", "application/pdf"}}}}}},
           {"response", {{"role", "assistant"}, {"content", "a cat"}, {"citations", {{{"title", "Cats"}, {"url", "https://cats.example"}}}}}},
           {"system_index", 1}, {"model", model}, {"temperature", 0.7}, {"max_tokens", 0},
           {"created_at", "2026-11-08T16:16:00"}, {"updated_at", "2026-11-08T16:16:05"}},
          {{"request", {{"role", "user"}, {"content", "bye"}, {"attachments", nullptr}}},
           {"response", nullptr},
           {"system_index", 1}, {"model", {{"provider_id", "unknownai"}, {"model_id", "x-1"}}}, {"temperature", 0.7},
           {"max_tokens", 2000}, {"created_at", "2026-11-08T16:17:00"}}}}};
    std::string bskc = JoinPath(dir, "Chat with Taylor.bskc");
    WriteZip(bskc, {{"conversation.json", conv.dump()},
                    {"attachments/pic.png", "PNG!"},
                    {"attachments/notes.txt", "hello"},
                    {"attachments/doc.pdf", "%PDF"}});

    ImportedConversation imp;
    std::string error;
    CHECK(ImportConversationFile(bskc, imp, error));
    if (!error.empty()) std::cerr << "    error: " << error << "\n";
    const Conversation& c = imp.conversation;
    CHECK_EQ(imp.source, std::string("Basilisk"));
    CHECK_EQ(c.title, std::string("Chat with Taylor"));  // no title: the file's name
    CHECK(c.type == ConversationType::Chat);
    CHECK_EQ(c.settings.systemPrompt.value_or("(none)"), std::string("Be Taylor."));  // the last exchange's
    CHECK(c.settings.temperature && std::abs(*c.settings.temperature - 0.7) < 1e-9);
    CHECK_EQ(c.settings.maxTokens.value_or(0), 2000);
    CHECK(c.settings.providerId.empty());  // no provider of those kinds here
    CHECK_EQ(c.createdAt, local);
    CHECK_EQ(imp.exchanges, 3);
    const auto& ms = imp.messages;
    CHECK_EQ(ms.size(), size_t{8});
    if (ms.size() == 8) {
        // Where it came from, and what did not come over.
        CHECK(GetNoteKind(ms[0]) == NoteKind::Note);
        CHECK(ms[0].content.find("Imported from Basilisk: 3 messages") != std::string::npos);
        CHECK(ms[0].content.find("unknownai") != std::string::npos);
        // The first exchange had another system prompt: kept in a note.
        CHECK(GetNoteKind(ms[1]) == NoteKind::Note && ms[1].content.find("Be brief.") != std::string::npos);
        CHECK(ms[2].role == Role::User && ms[2].content == "hello" && ms[2].createdAt == local);
        CHECK(ms[3].role == Role::Assistant && ms[3].content == "hi" && ms[3].model == "google/gemini-4-argon");
        CHECK_EQ(ms[3].createdAt, local + 5);
        CHECK(GetNoteKind(ms[4]) == NoteKind::Note && ms[4].content.find("the one this conversation uses now") != std::string::npos);
        // Attachments: images and PDFs go with the message, text files into it, links named.
        CHECK(ms[5].role == Role::User);
        CHECK(StartsWith(ms[5].content, "look"));
        CHECK(ms[5].content.find("[Attached file: notes.txt]\nhello") != std::string::npos);
        CHECK(ms[5].content.find("[Attached: https://example.com/a.png]") != std::string::npos);
        CHECK_EQ(ms[5].images.size(), size_t{2});
        if (ms[5].images.size() == 2) {
            CHECK_EQ(ms[5].images[0].mediaType, std::string("image/png"));
            CHECK_EQ(ms[5].images[0].name, std::string("pic.png"));
            CHECK_EQ(Base64Decode(ms[5].images[0].base64), std::string("PNG!"));
            CHECK(ms[5].images[1].IsPdf() && ms[5].images[1].name == "doc.pdf");
        }
        CHECK_EQ(ms[6].content, std::string("a cat\n\nSources:\n- Cats: https://cats.example"));
        CHECK(ms[7].role == Role::User && ms[7].content == "bye");  // no reply came
    }
    // Notes are never sent; the model gets the exchanges.
    CHECK_EQ(ContextMessages(ms).size(), size_t{5});

    // Saved in one go, images and all.
    Database db;
    CHECK(db.Open(JoinPath(dir, "import.db")));
    Conversation saved = imp.conversation;
    std::vector<Message> toSave = imp.messages;
    CHECK(db.CreateConversationWithMessages(saved, toSave));
    std::vector<Message> loaded = db.LoadMessages(saved.id);
    CHECK_EQ(loaded.size(), size_t{8});
    if (loaded.size() == 8) CHECK_EQ(loaded[5].images.size(), size_t{2});
    db.Close();

    // An older Basilisk file: one system prompt for the whole conversation.
    json old = {{"version", 1},
                {"title", "Old one"},
                {"system", {{"role", "system"}, {"content", "Old prompt"}}},
                {"messages", {{{"request", {{"role", "user"}, {"content", "q"}}},
                               {"response", {{"role", "assistant"}, {"content", "a"}}},
                               {"model", {{"provider_id", "openai"}, {"model_id", "gpt-4o"}}}}}}};
    ImportedConversation oldImp;
    CHECK(ImportBasiliskJson(old.dump(), nullptr, "file", oldImp, error));
    CHECK_EQ(oldImp.conversation.title, std::string("Old one"));
    CHECK_EQ(oldImp.conversation.settings.systemPrompt.value_or("(none)"), std::string("Old prompt"));
    CHECK_EQ(oldImp.messages.size(), size_t{3});  // the note, the question, the answer
    CHECK(!oldImp.conversation.settings.temperature);  // Basilisk's default 1: left to the model

    // Not a conversation.
    std::string notOne = JoinPath(dir, "plain.bskc");
    WriteFileText(notOne, "plain text");
    CHECK(!ImportConversationFile(notOne, oldImp, error) && !error.empty());

    // A real one, when asked for: only counts are printed.
    if (const char* real = std::getenv("FASTCHAT_TEST_BSKC"); real && *real) {
        ImportedConversation r;
        bool ok = ImportConversationFile(real, r, error);
        CHECK(ok);
        if (!ok) std::cerr << "    error: " << error << "\n";
        int notes = 0, images = 0;
        for (const auto& m : r.messages) {
            if (GetNoteKind(m) != NoteKind::None) notes++;
            images += static_cast<int>(m.images.size());
        }
        std::cout << "  real file: " << r.exchanges << " exchanges, " << r.messages.size() << " rows, " << notes
                  << " notes, " << images << " images, system prompt " << (r.conversation.settings.systemPrompt ? r.conversation.settings.systemPrompt->size() : 0)
                  << " chars, provider " << (r.conversation.settings.providerId.empty() ? "none" : "matched") << "\n";
        std::cout << "  first note: " << OneLine(r.messages.empty() ? std::string() : r.messages[0].content, 400) << "\n";
    }
}

#ifdef _WIN32
static void TestChatGPTPlan() {
    ProviderConfig config;
    config.id = NewId();
    config.kind = "chatgpt";
    config.baseUrl = "https://example.invalid";
    config.apiKey = "unused-api-key";
    auto provider = CreateProvider(config);
    CHECK(!provider->IsAgent());
    CHECK(!provider->GetAccountInfo(nullptr).ok);
    std::string error;
    std::vector<ModelInfo> models;
    CHECK(!provider->ListModels(models, error, nullptr));
    CHECK(error.find("Sign in") != std::string::npos);
    const auto result = provider->Chat(ChatRequest{}, StreamCallbacks{}, nullptr);
    CHECK(!result.ok && result.error.find("Sign in") != std::string::npos);
    CHECK(EffortLevelsFor("chatgpt", "gpt-6.1", nullptr).empty());
    ModelInfo model;
    model.effortLevels = {"low", "high"};
    CHECK(EffortLevelsFor("chatgpt", "gpt-6.1", &model) == model.effortLevels);

    std::string authorize;
    error.clear();
    CHECK(!SignInChatGPT(config.id, [&](const std::string& url) {
        authorize = url;
        return false;
    }, nullptr, error));
    CHECK(StartsWith(authorize, "https://auth.openai.com/api/accounts/authorize?"));
    CHECK(authorize.find("client_id=dynamic_agent_client") != std::string::npos);
    CHECK(authorize.find("code_challenge_method=S256") != std::string::npos);
    CHECK(authorize.find("chatgpt.tokens.use.direct") != std::string::npos);
    std::string encryptedHost;
    CHECK(ReadFileText(JoinPath(GetDataDir(), "chatgpt-host.dat"), encryptedHost));
    CHECK(StartsWith(encryptedHost, "dpapi:"));
    CHECK(!provider->GetAccountInfo(nullptr).ok);
}
#endif

int main(int argc, char** argv) {
    std::string dir = PathToUtf8(fs::temp_directory_path() / ("fastchat-test-" + NewId().substr(0, 8)));
    fs::create_directories(PathFromUtf8(dir));
    std::cout << "Test folder: " << dir << "\n";
    // Keep the model cache and anything else out of the real data folder.
#ifdef _WIN32
    _putenv_s("FASTCHAT_DATA_DIR", dir.c_str());
    // Freebuff keeps its chats in its own config folder; point that at the test
    // folder too, so the fake terminal's chats never touch the real ones.
    _putenv_s("FREEBUFF_CONFIG_DIR", JoinPath(dir, "freebuff").c_str());
#else
    setenv("FASTCHAT_DATA_DIR", dir.c_str(), 1);
    setenv("FREEBUFF_CONFIG_DIR", JoinPath(dir, "freebuff").c_str(), 1);
#endif

#ifdef _WIN32
    TestChatGPTPlan();
    if (argc == 2 && std::string_view(argv[1]) == "--chatgpt") {
        std::error_code ec;
        fs::remove_all(PathFromUtf8(dir), ec);
        std::cout << g_checks << " checks, " << g_failures << " failed\n";
        return g_failures ? 1 : 0;
    }
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--codex") {
        std::string root = JoinPath(dir, "project");
        fs::create_directories(PathFromUtf8(root));
        TestCodex(root);
        std::error_code ec;
        fs::remove_all(PathFromUtf8(dir), ec);
        std::cout << g_checks << " checks, " << g_failures << " failed\n";
        return g_failures ? 1 : 0;
    }

    std::cout << "Prism backends:";
    bool oneCore = false;
    for (const auto& name : Speech::PrismBackendNames()) {
        std::cout << " [" << name << "]";
        oneCore = oneCore || name == "OneCore";
    }
    std::cout << "\n";
    if (oneCore) {
        // OneCore runs on the Windows Runtime (C++/WinRT), which the Windows 7
        // stand-ins sit in front of: its voices still list, without speaking.
        // Getting here without a crash is the test; how many there are depends on
        // the system (Windows Server, as on CI, offers none).
        size_t voices = Speech::ListVoices("prism", "OneCore").size();
        std::cout << "OneCore voices: " << voices << "\n";
    }
    bool systemVoices = Speech::SystemVoicesAvailable();
#if !defined(_WIN32) && !defined(__APPLE__)
    // Speech Dispatcher: libspeechd may be there without the server (as on CI).
    if (systemVoices && !CreateSystemVoiceBackend()) {
        std::cout << "Speech Dispatcher cannot be reached: its voices are not tested\n";
        systemVoices = false;
    }
#endif
    if (systemVoices) {
#ifdef _WIN32
        // SAPI is COM; in FastChat wxWidgets has set COM up on the UI thread.
        HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
        // The system's own voices, without speaking: listed, and one can be chosen.
        auto t0 = std::chrono::steady_clock::now();
        std::vector<std::string> voices = Speech::ListVoices("system", "");
        auto t1 = std::chrono::steady_clock::now();
        std::cout << Speech::SystemVoicesName() << ": " << voices.size() << " in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() << " ms\n";
        // Listed on a worker thread for the settings (which open without
        // waiting), the same voices, then kept: asked again, they come at once.
        {
            std::vector<std::string> cached;
            CHECK(!Speech::CachedVoices("system", "", cached));
            std::mutex m;
            std::condition_variable cv;
            std::vector<std::string> background;
            int calls = 0;
            auto done = [&](const std::vector<std::string>& v) {
                std::lock_guard<std::mutex> lock(m);
                background = v;
                calls++;
                cv.notify_all();
            };
            Speech::LoadVoices("system", "", done);
            Speech::LoadVoices("system", "", done);  // while it lists: waits for the same list
            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait_for(lock, std::chrono::seconds(60), [&] { return calls == 2; });
            }
            CHECK_EQ(calls, 2);
            CHECK(background == voices);
            CHECK(Speech::CachedVoices("system", "", cached) && cached == voices);
            bool atOnce = false;
            Speech::LoadVoices("system", "", [&](const std::vector<std::string>& v) { atOnce = v == voices; });
            CHECK(atOnce);
        }
        CHECK(!voices.empty());
        auto backend = CreateSystemVoiceBackend();
        CHECK(backend && !voices.empty() && backend->SetVoice(voices.front()));
        CHECK(backend && !backend->SetVoice("No such voice"));
#ifdef _WIN32
        backend.reset();
        if (SUCCEEDED(com)) CoUninitialize();
#ifdef _WIN64
        // The 32-bit voices, through FastChatSapi32.exe (built beside the tests):
        // listed, and one says a sentence into a WAV file, silently.
        CHECK(fs::exists(PathFromUtf8(JoinPath(GetExecutableDir(), "FastChatSapi32.exe"))));
        std::vector<std::string> voices32 = Sapi32Voices();
        std::cout << "SAPI 5 32-bit voices: " << voices32.size() << "\n";
        if (!voices32.empty()) {
            std::string wav = JoinPath(dir, "sapi32.wav");
            std::string error;
            bool said = Sapi32SpeakToFile(voices32.front(), wav, "Hello from a 32-bit voice.", error);
            if (!said) std::cerr << "    " << voices32.front() << ": " << error << "\n";
            CHECK(said);
            std::error_code ec;
            auto size = fs::file_size(PathFromUtf8(wav), ec);
            std::cout << "  " << voices32.front() << " (32-bit) said it in " << size << " bytes of WAV\n";
            CHECK(!ec && size > 4000);
        }
        std::string err;
        CHECK(!Sapi32SpeakToFile("No such voice", JoinPath(dir, "none.wav"), "x", err) && !err.empty());
#endif
#endif
    }
    TestUtil();
    TestSse();
    TestSecrets();
    TestDatabase(dir);
    TestCodeTools(dir);
    TestSoundPacks();
    TestSoundPackImport(dir);
    TestBasiliskImport(dir);
    TestVoLlamaImport(dir);
    TestAttachments(dir);
    TestUpdater(dir);

    // Spoken templates: an emptied placeholder leaves no dangling colon.
    EventContext ctx;
    ctx.Set("summary", "");
    CHECK_EQ(ExpandTemplate("Approve command: {summary}", ctx), std::string("Approve command"));
    ctx.Set("model", "GLM");
    CHECK_EQ(ExpandTemplate("{model} is responding", ctx), std::string("GLM is responding"));

    std::cout << "Coding agents (fake Claude Code, Codex and Freebuff):\n";
    TestAgents(JoinPath(dir, "project"));

#ifdef _WIN32
    TestDesktop();
#elif defined(__APPLE__)
    TestDesktopMac();
#elif defined(__linux__)
    TestDesktopLinux();
#endif

    // The real Claude Code, when asked for (it uses the account it is logged in with).
    if (const char* real = std::getenv("FASTCHAT_REAL_CLAUDE"); real && *real) {
        std::cout << "Real Claude Code:\n";
        ProviderConfig claude;
        claude.id = "real-cc";
        claude.kind = "claude_code";
        claude.name = "Claude Code";
        std::string folder = JoinPath(dir, "real");
        fs::create_directories(PathFromUtf8(folder));
        TestListener pong = RunAgentTurn(claude, {}, "Reply with just the word pong.", false, true, folder);
        if (!pong.error.empty()) std::cerr << "    error: " << pong.error << "\n";
        CHECK(pong.outcome == ChatListener::Outcome::Done);
        CHECK(ToLower(pong.text).find("pong") != std::string::npos);
        std::cout << "  chat: " << OneLine(pong.text, 80) << "\n";
        TestListener write = RunAgentTurn(claude, {}, "Create a file named notes.txt containing the word hi, using your Write tool. Then say done.", true, true, folder);
        if (!write.error.empty()) std::cerr << "    error: " << write.error << "\n";
        CHECK(write.outcome == ChatListener::Outcome::Done);
        CHECK_EQ(write.approvals.size(), size_t{1});
        CHECK(fs::exists(PathFromUtf8(JoinPath(folder, "notes.txt"))));
        std::cout << "  write: " << write.messages.size() << " messages, approvals:";
        for (const auto& a : write.approvals) std::cout << " [" << a << "]";
        std::cout << "\n";
        TestListener again = RunAgentTurn(claude, write.messages, "What file did you just create? One short sentence, no tools.", true, true, folder);
        CHECK(again.outcome == ChatListener::Outcome::Done);
        CHECK(ToLower(again.text).find("notes") != std::string::npos);
        std::cout << "  resume: " << OneLine(again.text, 100) << "\n";
        AccountInfo account;
        if (AppProviderCache().GetAccount("real-cc", account)) std::cout << "  plan: " << account.summary << "\n";
    }

    const char* mock = std::getenv("FASTCHAT_MOCK");
    if (mock && *mock) {
        std::cout << "Providers against " << mock << ":\n";
        std::string root = JoinPath(dir, "project");
        TestProvider(mock, "openrouter", "/openai", "mock-model", root);
        TestProvider(mock, "openai", "/openai", "gpt-6.1-mock", root);
        TestOpenAIResponses(mock, root);
        TestWebTools(mock, root);
        TestProvider(mock, "anthropic", "/anthropic", "claude-opus-5-5", root);
        TestProvider(mock, "gemini", "/gemini", "gemini-mock", root);
        TestProvider(mock, "ollama", "/ollama", "mock:latest", root);
        TestImageRequests(mock);
        TestQueueRetryCompaction(mock, JoinPath(dir, "project"));

        // OpenRouter's account details
        auto p = CreateProvider(MockProvider(mock, "openrouter", "/openai"));
        AccountInfo info = p->GetAccountInfo(nullptr);
        CHECK(info.ok);
        CHECK(std::abs(info.creditsRemaining - 15.75) < 1e-9);
        // Costs: OpenRouter reports its own; Anthropic's come from the price table.
        // An error response becomes a readable message.
        ChatResult bad = QuickChat(MockProvider(mock, "openrouter", "/openai"), "fail", "x", nullptr);
        CHECK(!bad.ok);
        CHECK(bad.error.find("does not exist") != std::string::npos);
    } else {
        std::cout << "FASTCHAT_MOCK not set: provider tests skipped.\n";
    }

    std::error_code ec;
    fs::remove_all(PathFromUtf8(dir), ec);
    std::cout << g_checks << " checks, " << g_failures << " failed\n";
    return g_failures ? 1 : 0;
}
