// Codex App Server over JSON-RPC on standard input and output.

#include "core/providers/provider_impl.h"
#include "core/platform.h"
#include "core/util.h"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <set>

namespace {

std::string Str(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

json Object(const json& value, const char* key) {
    auto it = value.find(key);
    return it != value.end() && it->is_object() ? *it : json::object();
}

bool SendRpc(ChildProcess& child, const json& message) {
    return child.Write(JsonDump(message) + "\n");
}

bool Request(ChildProcess& child, int id, const char* method, const json& params) {
    return SendRpc(child, {{"id", id}, {"method", method}, {"params", params}});
}

json StartupRequest(ChildProcess& child, int id, const char* method, const json& params,
                    const std::atomic<bool>* cancel, std::string& error) {
    if (Request(child, id, method, params)) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        std::string line;
        while ((!cancel || !cancel->load()) && std::chrono::steady_clock::now() < deadline) {
            auto read = child.ReadLine(line, 100);
            if (read == ChildProcess::Read::End) break;
            if (read != ChildProcess::Read::Line) continue;
            json reply = json::parse(line, nullptr, false);
            if (!reply.is_object() || !reply.contains("id")) continue;
            if (reply.contains("method")) {
                SendRpc(child, {{"id", reply["id"]}, {"error", {{"code", -32601}, {"message", "Unsupported request during startup"}}}});
            } else if (reply["id"] == id) {
                error = Str(Object(reply, "error"), "message");
                return Object(reply, "result");
            }
        }
    }
    error = std::string("Codex did not answer ") + method;
    return json::object();
}

bool OpenServer(ChildProcess& child, const ProviderConfig& config, const std::string& folder,
                const std::atomic<bool>* cancel, std::string& error) {
    std::string program = config.baseUrl.empty() ? FindProgram("codex") : config.baseUrl;
    if (program.empty()) {
        error = "Codex was not found.";
        return false;
    }
    std::vector<std::pair<std::string, std::string>> env;
    if (!config.apiKey.empty()) env.emplace_back("CODEX_API_KEY", config.apiKey);
    if (!child.Start({program, "app-server"}, folder, env, error)) return false;
    StartupRequest(child, 1, "initialize",
                   {{"clientInfo", {{"name", "fastchat"}, {"version", APP_VERSION}}},
                    {"capabilities", {{"experimentalApi", true}, {"requestAttestation", false}}}}, cancel, error);
    if (!error.empty()) return false;
    if (SendRpc(child, {{"method", "initialized"}})) return true;
    error = "Could not initialize Codex App Server.";
    return false;
}

void AddUsage(AccountInfo& info, const json& limits, const std::string& bucket, bool status) {
    for (const char* key : {"primary", "secondary"}) {
        const json window = Object(limits, key);
        if (!window.contains("usedPercent") || !window["usedPercent"].is_number()) continue;
        const auto minutes = window.contains("windowDurationMins") && window["windowDurationMins"].is_number_integer()
                                 ? window["windowDurationMins"].get<int64_t>() : 0;
        std::string label = minutes == 10080 ? "7 days" : minutes <= 0 ? key :
                            minutes % 60 == 0 ? std::to_string(minutes / 60) + " hours" :
                            std::to_string(minutes) + " minutes";
        std::string usage = FormatPercent(window["usedPercent"].get<double>() / 100.0) + " used";
        if (status && info.summary.empty()) info.summary = "Plan " + usage + " (" + label + ")";
        if (window.contains("resetsAt") && window["resetsAt"].is_number_integer()) {
            const auto reset = window["resetsAt"].get<int64_t>();
            if (reset > 0) usage += ", resets " + FormatLocalTime(reset);
        }
        info.Add(bucket + " (" + label + ")", usage);
    }
}

class CodexInput {
public:
    ~CodexInput() {
        std::error_code ec;
        if (!m_folder.empty()) std::filesystem::remove_all(PathFromUtf8(m_folder), ec);
    }

    json Make(std::string text, const std::vector<ImageData>& files) {
        json input = json::array();
        for (const auto& file : files) {
            if (file.IsPdf()) {
                text += "\n\n[" + (file.name.empty() ? std::string("A PDF") : file.name) +
                        " was attached, but Codex cannot read PDFs.]";
                continue;
            }
            if (m_folder.empty()) {
                m_folder = JoinPath(JoinPath(GetDataDir(), "agent-images"), NewId());
                std::error_code ec;
                std::filesystem::create_directories(PathFromUtf8(m_folder), ec);
            }
            std::string ext = file.mediaType == "image/png" ? ".png" : file.mediaType == "image/gif" ? ".gif"
                              : file.mediaType == "image/webp" ? ".webp" : ".jpg";
            std::string path = JoinPath(m_folder, "image" + std::to_string(++m_count) + ext);
            if (WriteFileText(path, Base64Decode(file.base64))) {
                input.push_back({{"type", "localImage"}, {"path", path}});
            } else {
                text += "\n\n[FastChat could not prepare the attached image " + file.name + ".]";
            }
        }
        input.insert(input.begin(), json{{"type", "text"}, {"text", text}});
        return input;
    }

private:
    std::string m_folder;
    int m_count = 0;
};

std::string PermissionDetails(const json& permissions) {
    std::string details;
    const json fs = Object(permissions, "fileSystem");
    for (const char* mode : {"read", "write"}) {
        if (!fs.contains(mode) || !fs[mode].is_array()) continue;
        for (const auto& path : fs[mode]) {
            if (path.is_string()) details += std::string("\n") + mode + ": " + path.get<std::string>();
        }
    }
    if (fs.contains("entries") && fs["entries"].is_array()) {
        for (const auto& entry : fs["entries"]) {
            const json path = Object(entry, "path");
            std::string target = Str(path, "path");
            if (target.empty()) target = Str(path, "pattern");
            if (target.empty()) target = JsonDump(path);
            details += "\n" + Str(entry, "access") + ": " + target;
        }
    }
    auto network = permissions.find("network");
    if (network != permissions.end() && !network->is_null()) details += "\nNetwork: " + JsonDump(*network);
    return details;
}

class CodexProvider : public Provider {
public:
    using Provider::Provider;

    bool IsAgent() const override { return true; }

    std::string Program() const { return m_config.baseUrl.empty() ? FindProgram("codex") : m_config.baseUrl; }

    ChatResult RunAgent(const AgentTurn& turn, const AgentCallbacks& callbacks, const std::atomic<bool>* cancel) override;

    ChatResult Chat(const ChatRequest& request, const StreamCallbacks& callbacks, const std::atomic<bool>* cancel) override {
        AgentTurn turn;
        turn.request = request;
        AgentCallbacks cb;
        static_cast<StreamCallbacks&>(cb) = callbacks;
        return RunAgent(turn, cb, cancel);
    }

    bool ListModels(std::vector<ModelInfo>& out, std::string& error, const std::atomic<bool>*) override {
        std::string program = Program();
        if (program.empty()) {
            error = "Codex was not found. Install it, or set its program in the provider's settings.";
            return false;
        }
        std::string output;
        if (!CaptureProgram({program, "debug", "models"}, output, error, 30000)) {
            error = "Codex did not list its models (" + error + "). Type the model's name instead.";
            return false;
        }
        size_t start = output.find_first_of("[{");
        json root = start == std::string::npos ? json() : json::parse(output.substr(start), nullptr, false);
        const json* list = nullptr;
        if (root.is_array()) list = &root;
        else if (root.is_object()) {
            for (const char* key : {"models", "data", "items"}) {
                if (auto it = root.find(key); it != root.end() && it->is_array()) list = &*it;
            }
        }
        out.clear();
        if (list) {
            for (const auto& m : *list) {
                ModelInfo info;
                if (m.is_string()) info.id = m.get<std::string>();
                else if (m.is_object()) {
                    for (const char* key : {"slug", "id", "model", "name"}) {
                        if (info.id.empty()) info.id = Str(m, key);
                    }
                    info.name = Str(m, "display_name");
                    info.description = Str(m, "description");
                    info.contextLength = m.value("context_window", int64_t{0});
                }
                if (info.id.empty()) continue;
                if (info.name.empty()) info.name = info.id;
                info.reasoning = true;
                out.push_back(info);
            }
        }
        if (out.empty()) {
            error = "Codex's model list was not understood. Type the model's name instead.";
            return false;
        }
        return true;
    }

    AccountInfo GetAccountInfo(const std::atomic<bool>* cancel) override {
        AccountInfo info;
        info.fetchedAt = NowSeconds();
        std::string program = Program();
        if (program.empty()) {
            info.error = "Codex was not found.";
            return info;
        }
        info.Add("Program", program);
        if (!m_config.apiKey.empty()) {
            info.Add("Billing", "API key");
            info.ok = true;
            return info;
        }
        ChildProcess server;
        if (!OpenServer(server, m_config, {}, cancel, info.error)) {
            std::string details = OneLine(Trim(server.Stderr()), 400);
            if (!details.empty()) info.error += "\n" + details;
            return info;
        }
        std::string error;
        const json account = Object(StartupRequest(server, 2, "account/read", {{"refreshToken", false}}, cancel, error),
                                    "account");
        const std::string type = Str(account, "type");
        if (!type.empty()) info.Add("Login", type == "chatgpt" ? "ChatGPT" : type);
        const std::string plan = Str(account, "planType");
        if (!plan.empty()) info.Add("Plan", plan);
        const json usage = StartupRequest(server, 3, "account/rateLimits/read", json::object(), cancel, error);
        if (!error.empty()) info.Add("Plan usage", error);
        const json buckets = Object(usage, "rateLimitsByLimitId");
        if (buckets.empty()) AddUsage(info, Object(usage, "rateLimits"), "Codex", true);
        for (const auto& [id, bucket] : buckets.items()) {
            std::string name = Str(bucket, "limitName");
            AddUsage(info, bucket, id == "codex" ? "Codex" : name.empty() ? id : name, id == "codex");
        }
        if (info.summary.empty() && info.lines.size() == 1) info.Add("Plan usage", "No current Codex quota was reported.");
        info.ok = true;
        return info;
    }

private:
    std::unique_ptr<ChildProcess> m_server;
    std::string m_session;
    std::string m_model;
    json m_sandbox;
    std::string m_folder;
    std::string m_approval;
    int m_nextRequest = 0;
};

ChatResult CodexProvider::RunAgent(const AgentTurn& turn, const AgentCallbacks& callbacks, const std::atomic<bool>* cancel) {
    ChatResult result;
    std::string program = Program();
    if (program.empty()) {
        result.error = "Codex was not found. Install it, or set its program in the provider's settings.";
        return result;
    }
    std::string folder = turn.tools && !turn.folder.empty() ? turn.folder : AgentChatFolder();
    const ChatRequest& req = turn.request;
    const bool plan = turn.tools && turn.approval == "plan";
    bool writable = turn.tools && turn.approval != "deny" && !plan;
    std::error_code pathError;
    auto absoluteFolder = std::filesystem::absolute(PathFromUtf8(folder), pathError);
    if (pathError) {
        result.error = "Could not resolve Codex's working folder: " + folder;
        return result;
    }
    folder = PathToUtf8(absoluteFolder.lexically_normal());
    json sandbox = {{"type", writable ? "workspaceWrite" : "readOnly"},
                    {"networkAccess", writable && CodexNetworkAccess(m_config)}};
    if (writable) {
        json roots = json::array({folder});
        for (const auto& path : turn.codexWritableFolders) {
            auto root = PathFromUtf8(path);
            if (!root.is_absolute() || path.find('\0') != std::string::npos) {
                result.error = "Additional Codex writable folders must use absolute paths: " + path;
                return result;
            }
            roots.push_back(PathToUtf8(root.lexically_normal()));
        }
        sandbox["writableRoots"] = std::move(roots);
        sandbox["excludeTmpdirEnvVar"] = false;
        sandbox["excludeSlashTmp"] = false;
    }
    // Codex asks only when its rules or sandbox require approval. FastChat's
    // run-without-asking setting still lets the user review those requests.
    const char* approval = writable ? "on-request" : "never";
    // Clear live session grants when the selected workspace or policy changes.
    if (m_session != turn.resumeSession || m_folder != folder || m_sandbox != sandbox || m_approval != approval) {
        m_server.reset();
    }

    auto failure = [&]() {
        result.cancelled = cancel && cancel->load();
        if (m_server && !result.cancelled) {
            std::string err = Trim(SanitizeUtf8(m_server->Stderr()));
            result.errorDetails = "Program: " + program + "\nCodex App Server error output:\n" +
                                  (err.empty() ? "(nothing)" : TruncateUtf8(err, 4000)) + "\n";
        }
        m_server.reset();
        m_session.clear();
        return result;
    };

    if (!m_server) {
        m_session.clear();
        m_nextRequest = 1;
        m_server = std::make_unique<ChildProcess>();
        if (!OpenServer(*m_server, m_config, folder, cancel, result.error)) return failure();

        json params = {{"cwd", folder}, {"approvalPolicy", approval}, {"approvalsReviewer", "user"},
                       {"sandbox", writable ? "workspace-write" : "read-only"}};
        if (callbacks.askQuestions) params["config"]["features.default_mode_request_user_input"] = true;
        if (writable) params["config"]["features.request_permissions_tool"] = true;
        if (!req.model.empty() && req.model != "default") params["model"] = req.model;
        const char* method = "thread/start";
        if (!turn.resumeSession.empty()) {
            method = "thread/resume";
            params["threadId"] = turn.resumeSession;
            params["excludeTurns"] = true;
        } else if (turn.tools && !turn.codexSourceThread.empty()) {
            method = "thread/fork";
            params["threadId"] = turn.codexSourceThread;
            params["excludeTurns"] = true;
        }
        json opened = StartupRequest(*m_server, ++m_nextRequest, method, params, cancel, result.error);
        m_session = Str(Object(opened, "thread"), "id");
        m_model = Str(opened, "model");
        if (!result.error.empty() || m_session.empty()) {
            if (result.error.empty()) result.error = "Codex did not return a thread ID.";
            return failure();
        }
        m_folder = folder;
        m_sandbox = sandbox;
        m_approval = approval;
    }
    ChildProcess& child = *m_server;
    const std::string session = m_session;

    CodexInput attachments;
    std::string prompt = AgentPrompt(turn);
    if (!Trim(req.systemPrompt).empty()) prompt = "Instructions: " + req.systemPrompt + "\n\n" + prompt;
    json start = {{"threadId", session}, {"cwd", folder}, {"sandboxPolicy", sandbox},
                  {"approvalPolicy", approval}, {"approvalsReviewer", "user"},
                  {"input", attachments.Make(prompt, AgentAttachments(turn))}};
    if (!req.model.empty() && req.model != "default") start["model"] = req.model;
    if (!req.reasoningEffort.empty()) {
        start["effort"] = req.reasoningEffort == "none" ? "minimal" :
                          req.reasoningEffort == "max" ? "xhigh" : req.reasoningEffort;
    }
    const std::string model = start.contains("model") ? Str(start, "model") : m_model;
    if (plan && model.empty()) {
        result.error = "Select a Codex model to use Plan mode.";
        return failure();
    }
    if (!model.empty()) {
        start["collaborationMode"] = {{"mode", plan ? "plan" : "default"},
            {"settings", {{"model", model}, {"reasoning_effort", start.value("effort", json())},
                          {"developer_instructions", nullptr}}}};
    }
    const int startId = ++m_nextRequest;
    if (!Request(child, startId, "turn/start", start)) {
        result.error = "Could not send the turn to Codex.";
        return failure();
    }
    std::string reasoning;          // reasoning items go with the next message
    std::map<std::string, size_t> streamed;  // agent_message id -> characters already sent
    std::set<std::string> startedCommands;
    Message pending;
    bool hasPending = false;
    bool finished = false;

    auto post = [&](Message& m) {
        m.providerData["codex"] = {{"thread_id", session}};
        if (callbacks.onMessage) callbacks.onMessage(m);
    };
    auto flush = [&]() {
        if (!hasPending) return;
        hasPending = false;
        post(pending);
        pending = Message();
    };
    auto assistantWithCall = [&](const std::string& id, const std::string& name, const json& args) {
        flush();
        Message m;
        m.role = Role::Assistant;
        m.reasoning = reasoning;
        reasoning.clear();
        m.toolCalls.push_back({id, name, JsonDump(args)});
        post(m);
        return m.toolCalls.back();
    };
    auto toolResult = [&](const std::string& id, const std::string& name, const std::string& content, bool failed,
                          const std::string& summary) {
        Message t;
        t.role = Role::Tool;
        t.toolCallId = id;
        t.toolName = name;
        t.content = SanitizeUtf8(content);
        t.toolError = failed;
        t.reasoning = summary;
        post(t);
    };

    std::string turnId;
    bool interruptSent = false;
    bool steerRejected = false;
    int steerId = 0;
    std::vector<Message> steering;
    std::map<std::string, json> proposedItems;
    json usageBeforeTurn;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    auto nextSteerCheck = std::chrono::steady_clock::now();
    std::string line;
    while (!finished || steerId) {
        const auto now = std::chrono::steady_clock::now();
        if (cancel && cancel->load() && !interruptSent) {
            result.cancelled = true;
            if (turnId.empty() || !Request(child, ++m_nextRequest, "turn/interrupt",
                                           {{"threadId", session}, {"turnId", turnId}})) break;
            interruptSent = true;
            deadline = now + std::chrono::seconds(3);
        }
        if (now >= deadline && (interruptSent || turnId.empty() || steerId)) {
            if (!interruptSent) result.error = "Codex App Server did not respond in time.";
            break;
        }
        if (now >= nextSteerCheck && !interruptSent && !finished && !turnId.empty() && !steerId &&
            !steerRejected && callbacks.takeQueued && callbacks.restoreQueued && callbacks.onQueuedDelivered) {
            nextSteerCheck = now + std::chrono::milliseconds(100);
            steering = callbacks.takeQueued();
            if (!steering.empty()) {
                AgentTurn extra;
                extra.request.messages = steering;
                extra.resumeSession = session;
                steerId = ++m_nextRequest;
                deadline = now + std::chrono::seconds(30);
                if (!Request(child, steerId, "turn/steer",
                             {{"threadId", session}, {"expectedTurnId", turnId},
                              {"input", attachments.Make(AgentPrompt(extra), AgentAttachments(extra))}})) break;
            }
        }
        ChildProcess::Read r = child.ReadLine(line, 100);
        if (r == ChildProcess::Read::End) break;
        if (r == ChildProcess::Read::Timeout) continue;
        json ev = json::parse(line, nullptr, false);
        if (!ev.is_object()) continue;
        std::string type = Str(ev, "method");
        if (type.empty() && ev.contains("id")) {
            const json& id = ev["id"];
            if (id == startId) {
                if (ev.contains("error")) {
                    result.error = Str(Object(ev, "error"), "message");
                    if (result.error.empty()) result.error = "Codex rejected the turn.";
                    break;
                }
                turnId = Str(Object(Object(ev, "result"), "turn"), "id");
            } else if (steerId && id == steerId) {
                steerId = 0;
                if (ev.contains("error")) {
                    callbacks.restoreQueued(std::move(steering));
                    steerRejected = true;
                } else {
                    flush();
                    for (auto& message : steering) callbacks.onQueuedDelivered(message);
                }
                steering.clear();
            }
            continue;
        }
        const json params = Object(ev, "params");
        const std::string eventThread = Str(params, "threadId");
        const std::string eventTurn = Str(params, "turnId");
        bool matches = eventThread == session && (turnId.empty() || eventTurn.empty() || eventTurn == turnId);
        if (ev.contains("id")) {
            json reply;
            bool mayApprove = matches && writable &&
                              !interruptSent && callbacks.approvePermission;
            if (type == "item/tool/requestUserInput" || type == "tool/requestUserInput") {
                json answers = json::object();
                if (matches && !interruptSent && callbacks.askQuestions) {
                    std::vector<AgentQuestion> questions;
                    std::vector<std::string> ids;
                    for (const auto& entry : params.value("questions", json::array())) {
                        std::string id = Str(entry, "id");
                        if (id.empty()) continue;
                        AgentQuestion question;
                        question.header = Str(entry, "header");
                        question.question = Str(entry, "question");
                        question.secret = entry.value("isSecret", false);
                        if (auto options = entry.find("options"); options != entry.end() && options->is_array()) {
                            for (const auto& option : *options)
                                question.options.push_back({Str(option, "label"), Str(option, "description")});
                        }
                        ids.push_back(std::move(id));
                        questions.push_back(std::move(question));
                    }
                    std::vector<std::string> responses;
                    if (!questions.empty() && callbacks.askQuestions(questions, responses) && responses.size() == ids.size()) {
                        for (size_t i = 0; i < ids.size(); ++i)
                            answers[ids[i]] = {{"answers", json::array({responses[i]})}};
                    }
                }
                reply = {{"result", {{"answers", answers}}}};
            } else if (type == "item/permissions/requestApproval") {
                const json requested = Object(params, "permissions");
                std::string details = PermissionDetails(requested);
                PermissionDecision decision = PermissionDecision::Deny;
                if (mayApprove && !details.empty()) {
                    decision = callbacks.approvePermission("Codex requests additional permissions." + details +
                                                           "\nWorking folder: " + Str(params, "cwd") +
                                                           "\n" + Str(params, "reason"), true);
                }
                json granted = json::object();
                if (decision != PermissionDecision::Deny) {
                    for (const char* key : {"fileSystem", "network"}) {
                        if (requested.contains(key) && !requested[key].is_null()) granted[key] = requested[key];
                    }
                }
                reply = {{"result", {{"permissions", granted},
                                     {"scope", decision == PermissionDecision::AllowSession ? "session" : "turn"}}}};
            } else if (type == "item/commandExecution/requestApproval" || type == "item/fileChange/requestApproval") {
                const bool command = type == "item/commandExecution/requestApproval";
                std::string details = Str(params, "reason");
                const json network = Object(params, "networkApprovalContext");
                const json proposed = proposedItems[Str(params, "itemId")];
                bool identified = false;
                if (!network.empty()) {
                    details += "\nNetwork destination: " + Str(network, "host") + " (" + Str(network, "protocol") + ")";
                    identified = !Str(network, "host").empty();
                } else if (command) {
                    std::string cmd = Str(params, "command");
                    if (cmd.empty()) cmd = Str(proposed, "command");
                    std::string cwd = Str(params, "cwd");
                    if (cwd.empty()) cwd = Str(proposed, "cwd");
                    details += "\nCommand: " + cmd + "\nWorking folder: " + cwd;
                    details += PermissionDetails(Object(params, "additionalPermissions"));
                    identified = !cmd.empty() && Str(params, "kind") != "writeStdin";
                } else {
                    std::string root = Str(params, "grantRoot");
                    if (!root.empty()) details += "\nWritable folder: " + root;
                    for (const auto& change : proposed.value("changes", json::array())) {
                        details += "\n" + Str(Object(change, "kind"), "type") + ": " + Str(change, "path");
                        std::string destination = Str(Object(change, "kind"), "move_path");
                        if (!destination.empty()) details += " -> " + destination;
                        identified = true;
                    }
                    identified = identified || !root.empty();
                }
                auto available = params.find("availableDecisions");
                auto supports = [&](const char* decision) {
                    return available == params.end() || !available->is_array() ||
                           std::find(available->begin(), available->end(), decision) != available->end();
                };
                bool allowed = mayApprove && identified && supports("accept") &&
                               callbacks.approvePermission(Trim(details), false) == PermissionDecision::AllowOnce;
                reply = {{"result", {{"decision", allowed ? "accept" : supports("decline") ? "decline" : "cancel"}}}};
            } else {
                reply = {{"error", {{"code", -32601}, {"message", "FastChat does not support this Codex request"}}}};
            }
            reply["id"] = ev["id"];
            if (!SendRpc(child, reply)) break;
            continue;
        }
        if (type == "account/rateLimits/updated" && callbacks.onLimits && m_config.apiKey.empty()) {
            const json bucket = Object(params, "rateLimits");
            const std::string id = Str(bucket, "limitId");
            if (id.empty() || id == "codex") {
                AccountInfo usage;
                AddUsage(usage, bucket, "Codex", true);
                if (!usage.lines.empty()) callbacks.onLimits(usage.lines, usage.summary);
            }
        }
        if (!matches) continue;
        if (type == "turn/started") {
            turnId = Str(Object(params, "turn"), "id");
        } else if (type == "item/agentMessage/delta") {
            std::string delta = Str(params, "delta");
            streamed[Str(params, "itemId")] += delta.size();
            if (callbacks.onText) callbacks.onText(delta);
        } else if (type == "item/started" || type == "item/completed") {
            const json& item = Object(params, "item");
            std::string itype = Str(item, "type");
            std::string id = Str(item, "id");
            bool done = type == "item/completed";
            if (itype == "commandExecution" || itype == "fileChange") {
                if (done) proposedItems.erase(id);
                else proposedItems[id] = item;
            }
            if (itype == "agentMessage") {
                std::string text = Str(item, "text");
                size_t& sent = streamed[id];
                if (text.size() > sent && callbacks.onText) callbacks.onText(text.substr(sent));
                sent = std::max(sent, text.size());
                if (done) {
                    flush();
                    pending = Message();
                    pending.role = Role::Assistant;
                    pending.content = text;
                    pending.reasoning = reasoning;
                    reasoning.clear();
                    hasPending = true;
                }
            } else if (itype == "plan" && done) {
                const std::string text = Str(item, "text");
                if (!text.empty()) {
                    if (plan) result.proposedPlan = text;
                    flush();
                    pending.role = Role::Assistant;
                    pending.content = text;
                    hasPending = true;
                }
            } else if (itype == "reasoning") {
                if (done) {
                    const auto summary = item.value("summary", std::vector<std::string>{});
                    for (const auto& text : summary) {
                        if (callbacks.onReasoning) callbacks.onReasoning(text);
                        reasoning += (reasoning.empty() ? "" : "\n\n") + text;
                    }
                }
            } else if (itype == "commandExecution") {
                std::string command = Str(item, "command");
                if (type == "item/started") {
                    startedCommands.insert(id);
                    ToolCall call = assistantWithCall(id, "run_command", {{"command", command}});
                    if (callbacks.onToolRunning) callbacks.onToolRunning(call, "Run: " + OneLine(command, 200));
                } else if (done) {
                    std::string status = Str(item, "status");
                    std::string output = Str(item, "aggregatedOutput");
                    int64_t code = item.contains("exitCode") && item["exitCode"].is_number() ? item["exitCode"].get<int64_t>() : -1;
                    if (status == "declined") output += "\n(Codex's sandbox declined this command.)";
                    if (code >= 0) output += "\nExit code: " + std::to_string(code);
                    bool failed = status != "completed" || code > 0;
                    // A command Codex reports only when finished still needs its call.
                    if (!startedCommands.count(id)) assistantWithCall(id, "run_command", {{"command", command}});
                    toolResult(id, "run_command", output, failed,
                               "Ran " + OneLine(command, 80) + (code >= 0 ? ", exit code " + std::to_string(code) : ""));
                }
            } else if (itype == "fileChange" && done) {
                std::string list, summary;
                int count = 0;
                for (const auto& c : item.value("changes", json::array())) {
                    list += Str(Object(c, "kind"), "type") + ": " + Str(c, "path") + "\n";
                    summary += (count++ ? ", " : "") + PathToUtf8(PathFromUtf8(Str(c, "path")).filename());
                }
                assistantWithCall(id, "apply_patch", {{"changes", item.value("changes", json::array())}});
                toolResult(id, "apply_patch", list, Str(item, "status") != "completed", "Changed " + summary);
            } else if (itype == "mcpToolCall" && done) {
                std::string name = Str(item, "server") + "." + Str(item, "tool");
                assistantWithCall(id, name, item.value("arguments", json::object()));
                std::string content = item.contains("result") && !item["result"].is_null() ? JsonDump(item["result"]) : std::string();
                if (item.contains("error") && item["error"].is_object()) content += Str(item["error"], "message");
                toolResult(id, name, content, Str(item, "status") == "failed", "Used " + name);
            } else if (itype == "webSearch" && done) {
                std::string query = Str(item, "query");
                assistantWithCall(id, "web_search", {{"query", query}});
                toolResult(id, "web_search", item.contains("results") ? JsonDump(item["results"]) : std::string(), false,
                           "Searched the web for " + query);
            }
        } else if (type == "thread/tokenUsage/updated") {
            const json usage = Object(params, "tokenUsage");
            const json last = Object(usage, "last");
            const json total = Object(usage, "total");
            if (usageBeforeTurn.is_null()) usageBeforeTurn = json::object();
            for (const auto& [key, field] : {
                     std::pair{"cachedInputTokens", &Usage::cachedInputTokens},
                     std::pair{"cacheWriteInputTokens", &Usage::cacheWriteTokens},
                     std::pair{"inputTokens", &Usage::inputTokens},
                     std::pair{"outputTokens", &Usage::outputTokens},
                     std::pair{"reasoningOutputTokens", &Usage::reasoningTokens}}) {
                int64_t count = last.value(key, int64_t{0});
                if (!total.contains(key)) {
                    result.usage.*field = count;
                    continue;
                }
                int64_t cumulative = total.value(key, int64_t{0});
                if (!usageBeforeTurn.contains(key)) usageBeforeTurn[key] = cumulative - count;
                result.usage.*field = std::max<int64_t>(0, cumulative - usageBeforeTurn.value(key, int64_t{0}));
            }
        } else if (type == "turn/completed") {
            const json completed = Object(params, "turn");
            if (!turnId.empty() && Str(completed, "id") != turnId) continue;
            const std::string status = Str(completed, "status");
            if (status == "interrupted") result.cancelled = true;
            if (status == "failed") {
                result.error = Str(Object(completed, "error"), "message");
                if (result.error.empty()) result.error = "Codex could not finish the turn.";
            }
            finished = true;
        }
    }
    if (!steering.empty()) callbacks.restoreQueued(std::move(steering));
    if (hasPending) pending.usage = result.usage;
    flush();
    result.providerData["codex"] = {{"thread_id", session}};
    if ((!finished || steerId) && result.error.empty() && !result.cancelled) {
        std::string err = Trim(SanitizeUtf8(child.Stderr()));
        result.error = err.empty() ? "Codex ended without finishing the turn." : "Codex: " + OneLine(err, 400);
    }
    if (!result.error.empty() || !finished || steerId) return failure();
    result.model = req.model;
    result.ok = !result.cancelled;
    return result;
}

}  // namespace

std::string PreviewCodexSession(const ProviderConfig& config, const std::string& folder,
                               const std::string& id, std::string& error) {
    ChildProcess server;
    if (!OpenServer(server, config, folder, nullptr, error)) return {};
    const json reply = StartupRequest(server, 2, "thread/turns/list",
        {{"threadId", id}, {"limit", 3}, {"sortDirection", "desc"}, {"itemsView", "full"}}, nullptr, error);
    const json turns = reply.value("data", json::array());
    std::string preview;
    for (auto turn = turns.rbegin(); turn != turns.rend(); ++turn) {
        for (const auto& item : turn->value("items", json::array())) {
            std::string type = Str(item, "type");
            if (type == "agentMessage") {
                const std::string text = Str(item, "text");
                if (!text.empty()) preview += "Codex\n" + TruncateUtf8(text, 2000) + "\n\n";
            } else if (type == "userMessage") {
                for (const auto& part : item.value("content", json::array())) {
                    if (Str(part, "type") == "text") {
                        const std::string text = Str(part, "text");
                        if (!text.empty()) preview += "You\n" + TruncateUtf8(text, 2000) + "\n\n";
                    }
                }
            }
        }
    }
    return Trim(preview);
}

CodexSandboxReport CheckCodexSandbox(const ProviderConfig& config, const std::string& folder, bool setup) {
    const std::string program = config.baseUrl.empty() ? FindProgram("codex") : config.baseUrl;
    CodexSandboxReport report;
    if (program.empty()) {
        report.details = "Codex was not found. Check the executable in the Codex provider settings.";
        return report;
    }
    report.details = "Program: " + program;
    if (!folder.empty()) report.details += "\nWorkspace: " + folder;
    std::string version, error;
    if (CaptureProgram({program, "--version"}, version, error, 5000))
        report.details += "\nVersion: " + OneLine(Trim(version), 120);
    error.clear();
    ChildProcess server;
    if (!OpenServer(server, config, folder, nullptr, error)) {
        report.details += "\n\nApp Server could not start: " + error;
        const std::string stderrText = Trim(SanitizeUtf8(server.Stderr()));
        if (!stderrText.empty()) report.details += "\n" + TruncateUtf8(stderrText, 2000);
        return report;
    }
    const json readiness = StartupRequest(server, 2, "windowsSandbox/readiness", json::object(), nullptr, error);
    const std::string status = Str(readiness, "status");
    report.needsSetup = status == "notConfigured" || status == "updateRequired";
    if (!error.empty()) {
        report.details += "\n\nCould not check Windows sandbox readiness: " + error;
    } else if (status == "ready") {
        report.details += "\n\nCodex reports that the Windows sandbox is ready.";
    } else if (report.needsSetup) {
        report.details += status == "notConfigured" ? "\n\nCodex reports that the Windows sandbox needs setup."
                                                     : "\n\nCodex reports that the Windows sandbox setup needs an update.";
    } else {
        report.details += "\n\nCodex did not report Windows sandbox readiness.";
    }
    if (!setup || !report.needsSetup) return report;
    json params = {{"mode", "elevated"}};
    if (!folder.empty()) params["cwd"] = folder;
    if (!Request(server, 3, "windowsSandbox/setupStart", params)) {
        report.details += "\nCould not send the setup request to Codex.";
        return report;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
    std::string line;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto read = server.ReadLine(line, 100);
        if (read == ChildProcess::Read::End) break;
        if (read != ChildProcess::Read::Line) continue;
        const json event = json::parse(line, nullptr, false);
        if (!event.is_object()) continue;
        if (Str(event, "method") == "windowsSandbox/setupCompleted") {
            const auto completed = Object(event, "params");
            const bool success = completed.value("success", false);
            report.needsSetup = !success;
            report.details += success ? "\n\nWindows sandbox setup completed." :
                                        "\n\nWindows sandbox setup failed: " + Str(completed, "error");
            return report;
        }
        if (event.value("id", json()) == 3 && !Object(event, "result").value("started", false)) {
            report.details += "\n\nWindows sandbox setup did not start. " + Str(Object(event, "error"), "message");
            return report;
        }
    }
    report.details += "\n\nCodex did not report that sandbox setup completed.";
    return report;
}

namespace {

json CodexSessionListParams(const std::string& folder, bool workspaceOnly) {
    json params = {{"currentAccountOnly", true}, {"sortKey", "updated_at"},
                   {"limit", 50}, {"sourceKinds", {"cli", "vscode", "exec", "appServer", "unknown"}}};
    if (workspaceOnly) params["cwd"] = folder;
    return params;
}

template <typename Visit>
bool VisitCodexPages(ChildProcess& server, int& requestId, const char* method, json params,
                     std::string& error, Visit visit) {
    std::set<std::string> cursors;
    for (;;) {
        const json page = StartupRequest(server, requestId++, method, params, nullptr, error);
        if (!error.empty()) return false;
        for (const auto& entry : page.value("data", json::array())) visit(entry);
        std::string cursor = Str(page, "nextCursor");
        if (cursor.empty()) return true;
        if (!cursors.insert(cursor).second) {
            error = "Codex returned the same page twice.";
            return false;
        }
        params["cursor"] = std::move(cursor);
    }
}

}  // namespace

std::vector<std::string> ListCodexWorkspaces(const ProviderConfig& config, std::string& error) {
    ChildProcess server;
    if (!OpenServer(server, config, {}, nullptr, error)) return {};
    int requestId = 2;
    std::vector<std::string> paths;
    std::set<std::string> seen;
    auto add = [&](const std::string& path) {
        if (path.empty()) return;
        auto normalized = PathFromUtf8(path).lexically_normal();
        if (!normalized.is_absolute()) return;
        auto key = PathToUtf8(normalized.make_preferred());
#ifdef _WIN32
        key = ToLower(key);
#endif
        if (seen.insert(key).second) paths.push_back(path);
    };
    std::string projectError;
    // Older App Servers may only know about workspaces through saved sessions.
    VisitCodexPages(server, requestId, "project/list", {{"limit", 50}}, projectError, [&](const json& project) {
        for (const auto& root : project.value("roots", json::array())) add(Str(root, "path"));
    });
    if (!VisitCodexPages(server, requestId, "thread/list", CodexSessionListParams({}, false), error,
                        [&](const json& thread) { add(Str(thread, "cwd")); }) && !paths.empty()) {
        error.clear();
    }
    return paths;
}

std::vector<std::pair<std::string, std::string>> ListCodexSessions(
    const ProviderConfig& config, const std::string& folder, bool workspaceOnly, std::string& error) {
    ChildProcess server;
    if (!OpenServer(server, config, folder, nullptr, error)) return {};
    int requestId = 2;
    std::vector<std::pair<std::string, std::string>> result;
    std::set<std::string> ids;
    if (!VisitCodexPages(server, requestId, "thread/list", CodexSessionListParams(folder, workspaceOnly), error,
        [&](const json& thread) {
            std::string id = Str(thread, "id");
            if (id.empty() || !ids.insert(id).second) return;
            std::string name = Str(thread, "name");
            if (name.empty()) name = OneLine(Str(thread, "preview"), 120);
            if (name.empty()) name = "Untitled Codex session";
            std::string workspace = Str(thread, "cwd");
            if (!workspace.empty()) name += " — " + workspace;
            if (thread.contains("updatedAt") && thread["updatedAt"].is_number_integer())
                name += " (" + FormatLocalTime(thread["updatedAt"].get<int64_t>()) + ")";
            result.emplace_back(std::move(id), std::move(name));
        })) return {};
    return result;
}

std::unique_ptr<Provider> CreateCodexProvider(const ProviderConfig& config) {
    return std::make_unique<CodexProvider>(config);
}
