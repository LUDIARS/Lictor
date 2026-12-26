// Domain: session-coordination
#include "lictor/sidecar.hpp"

#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

#include "lictor/ask_question_relay.hpp"
#include "lictor/collaboration_transport.hpp"
#include "lictor/delegation_inject.hpp"
#include "lictor/fs_rpc.hpp"
#include "lictor/implementation_bind.hpp"
#include "lictor/osc.hpp"
#include "lictor/platform.hpp"
#include "lictor/pr_submit.hpp"
#include "lictor/report_append_error.hpp"
#include "lictor/rt.hpp"
#include "lictor/runtime_model_effort.hpp"
#include "lictor/send_file_relay.hpp"
#include "lictor/service_operation.hpp"
#include "lictor/sidecar_chains.hpp"
#include "lictor/structor/structor_runner.hpp"
#include "lictor/structor/worktree_request.hpp"
#include "lictor/version.hpp"
#include "lictor/work_chains.hpp"
#include "lictor/working_target_relay.hpp"
#include "portus/http.hpp"

namespace lictor {

bool is_loopback_peer(const std::string& remote_addr) {
    return remote_addr == "127.0.0.1" || remote_addr == "::1" || remote_addr == "::ffff:127.0.0.1";
}

std::optional<std::string> request_refusal(const std::optional<std::string>& origin,
                                           const std::optional<std::string>& host) {
    if (origin) return "origin_not_allowed";
    std::string name = host.value_or("");
    if (const auto colon = name.rfind(':');
        colon != std::string::npos && name.find_first_not_of("0123456789", colon + 1) == std::string::npos)
        name.resize(colon);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    if (name == "127.0.0.1" || name == "localhost") return std::nullopt;
    return "host_not_allowed";
}

std::optional<std::string> resolve_discord_channel_id(const SidecarContext& ctx, const std::string& channel) {
    if (!ctx.meta.discord) return std::nullopt;
    const DiscordChannels& d = *ctx.meta.discord;
    if (channel == "chitchat") return d.meta_channels.chitchat;
    if (channel == "consultation") return d.meta_channels.consultation;
    if (channel == "報告" || channel == "houkoku") return d.meta_channels.houkoku;
    if (channel == "system") return d.meta_channels.system;
    if (channel == "session") return d.session_channel_id;
    return std::nullopt;
}

std::string build_answer_sequence(double choice, bool escape_first) {
    if (!std::isfinite(choice) || std::trunc(choice) != choice || choice < 1 || choice > 50)
        throw std::invalid_argument("choice must be an integer in [1, 50]");
    std::string seq;
    if (escape_first) seq += "\x1b";
    for (int i = 1; i < static_cast<int>(choice); ++i) seq += "\x1b[B";
    seq += "\r";
    return seq;
}

namespace {

using portus::Reply;
using portus::RequestContext;

Reply write_json(int status, const Json& body) {
    return Reply(status, js::stringify(body), {{"content-type", "application/json"}});
}

Reply error(int status, const std::string& message) { return write_json(status, Json::object({{"error", message}})); }

// A relay that Concordia did not carry out (spec/interface/sidecar-relay.md).
Reply relay_error(const ConcordiaError& e) {
    switch (e.kind) {
        case ConcordiaError::Kind::rejected: return error(e.status, e.word.empty() ? "concordia_rejected" : e.word);
        case ConcordiaError::Kind::unavailable: return error(502, "concordia_unavailable");
        case ConcordiaError::Kind::outcome_unknown: break;
    }
    return error(502, "concordia_outcome_unknown");
}

struct JsonResult {
    bool ok = false;
    Json value;
    std::string error;
};

// readJson: 64 KiB cap, empty body -> {}, otherwise JSON.parse (any JSON value).
JsonResult read_json(const RequestContext& rc) {
    if (rc.body.size() > kMaxBodyBytes) return {false, Json(), "body too large"};
    if (rc.body.empty()) return {true, Json::object(), ""};
    auto parsed = js::parse(rc.body);
    if (!parsed) return {false, Json(), "invalid JSON"};
    return {true, std::move(*parsed), ""};
}

const Json* field(const Json& v, std::string_view k) { return v.is_object() ? v.find(k) : nullptr; }

std::optional<std::string> str_of(const Json& v, std::string_view k) {
    const Json* f = field(v, k);
    if (f && f->is_string()) return f->as_string();
    return std::nullopt;
}

bool is_safe_integer(const Json* v) {
    if (!v || !v->is_number()) return false;
    const double d = v->as_number();
    return std::isfinite(d) && std::trunc(d) == d && std::fabs(d) <= 9007199254740991.0;
}

std::optional<std::string> query_param(const RequestContext& rc, std::string_view k) {
    const Json* v = rc.query.find(k);
    if (!v) return std::nullopt;
    if (v->is_string()) return v->as_string();
    if (v->is_array() && !v->items().empty() && v->items().front().is_string()) return v->items().front().as_string();
    return js::to_string(*v);
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// decodeURIComponent; throws "URI malformed" like the JS URIError.
std::string decode_uri_component(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 2 >= s.size()) throw std::runtime_error("URI malformed");
        const int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
        if (hi < 0 || lo < 0) throw std::runtime_error("URI malformed");
        out += static_cast<char>(hi * 16 + lo);
        i += 2;
    }
    // The decoded bytes must form valid UTF-8.
    for (std::size_t i = 0; i < out.size();) {
        const auto c = static_cast<unsigned char>(out[i]);
        const std::size_t n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 9;
        if (n == 9 || i + n >= out.size() + (n == 0 ? 1 : 0) || (n > 0 && i + n > out.size() - 1))
            throw std::runtime_error("URI malformed");
        for (std::size_t k = 1; k <= n; ++k)
            if ((static_cast<unsigned char>(out[i + k]) >> 6) != 2) throw std::runtime_error("URI malformed");
        i += n + 1;
    }
    return out;
}

std::string default_author_label(const SidecarContext& ctx) {
    std::optional<std::string> role;
    std::optional<std::string> display_name;
    if (ctx.meta.persona && ctx.meta.persona->is_object()) {
        const Json* name = ctx.meta.persona->find("name");
        if (name && !name->is_null()) role = js::to_string(*name);
        const Json* dn = ctx.meta.persona->find("display_name");
        if (dn && !dn->is_null()) display_name = js::to_string(*dn);
    }
    if (!role) role = ctx.role_label;
    if (role && !role->empty() && display_name && !display_name->empty()) return *role + " / " + *display_name;
    if (role && !role->empty()) return *role;
    if (display_name && !display_name->empty()) return *display_name;
    return "lictor";
}

// 許可の画面が開いている。 コマンドの Enter が答えになるので打たない。 済んでから送り直してよい。
constexpr const char* kPermissionPending = "permission_pending";
constexpr const char* kNoPty = "pty not available — sidecar not wrapping a claude session";
constexpr const char* kNoConcordia = "Concordia not registered for this session";

// Threads that run handlers, and how many of them may wait on another service or a child process at
// once. The rest stay free for health and local reads, which must answer while others wait.
constexpr int kWorkerThreads = 12;
constexpr int kMaxWaiting = 8;
constexpr int kClosePollMs = 250;
constexpr std::size_t kMaxServiceCode = 64;  // Concordia's limit
constexpr int kSendFileTimeoutMs = 8'000;  // the hook waits 15 s

// Routes that wait on Concordia or Structor before they answer, or search files for seconds.
bool waits_on_others(const std::string& method, const std::string& path) {
    if (method == "GET") return str::starts_with(path, "/v1/conflicts") || str::starts_with(path, "/v1/fs/grep");
    if (method != "POST") return false;
    static constexpr std::string_view kPaths[] = {
        "/v1/chat", "/v1/report", "/v1/event", "/v1/lictor/task", "/v1/pr/submit", "/v1/worktree",
        "/v1/internal/ask-question", "/v1/internal/send-file",
        "/v1/delegation/invoke", "/v1/cloud-work/runs", "/v1/taskflow/tasks"};
    return std::find(std::begin(kPaths), std::end(kPaths), path) != std::end(kPaths) ||
           str::starts_with(path, "/v1/collaboration/") || str::starts_with(path, "/v1/implementation-tools/");
}

// One of the kMaxWaiting places, for as long as this object lives.
class WaitingPlace {
public:
    explicit WaitingPlace(std::atomic<int>& count) : count_(count), taken_(count.fetch_add(1) < kMaxWaiting) {}
    ~WaitingPlace() { count_.fetch_sub(1); }
    WaitingPlace(const WaitingPlace&) = delete;
    WaitingPlace& operator=(const WaitingPlace&) = delete;
    explicit operator bool() const { return taken_; }

private:
    std::atomic<int>& count_;
    bool taken_;
};

// The answer of a request that asked for a chain, or of any other.
class Answers {
public:
    Answers(SidecarChains& chains, const RequestContext& rc, const Json& body) : chains_(chains), rc_(rc), chain_(SidecarChains::asked_for(body)) {}
    Reply refuse(int status, const std::string& message) const {
        if (!chain_) return error(status, message);
        const auto kind = status == 400 ? portus::ChainError::invalid_argument : portus::ChainError::unavailable;
        return reply(portus::chain_http_refusal(status, {portus::to_string(kind), status == 503, message}));
    }
    bool chain() const { return chain_; }
    Reply begin(ChainWork work) const { return reply(chains_.begin(rc_.body, std::move(work))); }
    static Reply reply(const portus::ChainHttpAnswer& answer) {
        return Reply(answer.status, answer.body, {{"content-type", "application/json"}});
    }

private:
    SidecarChains& chains_;
    const RequestContext& rc_;
    bool chain_;
};

// "/api/chains/<chain>/<call>", with "/cancel" behind it for a cancel. nullopt: another shape.
std::optional<std::array<std::string_view, 3>> chain_path(std::string_view path) {
    constexpr std::string_view kPrefix = "/api/chains/";
    if (!path.starts_with(kPrefix)) return std::nullopt;
    path.remove_prefix(kPrefix.size());
    std::array<std::string_view, 3> parts;
    for (auto& part : parts) {
        const auto slash = path.find('/');
        part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
    }
    if (parts[0].empty() || parts[1].empty() || !path.empty()) return std::nullopt;
    return parts;
}

// The items of the operation itself.
Json without_context(const Json& body) {
    if (!body.is_object()) return body;
    Json out = Json::object();
    for (const auto& [key, value] : body.members())
        if (key != "ctx") out.set(key, value);
    return out;
}

bool registered(const SidecarContext& ctx) { return ctx.concordia && ctx.session_id && !ctx.session_id->empty(); }

}  // namespace

struct Sidecar::Impl : std::enable_shared_from_this<Sidecar::Impl> {
    std::shared_ptr<SidecarContext> ctx;
    std::unique_ptr<PermissionRuntime> permissions;
    std::unique_ptr<portus::HttpServer> server;
    std::mutex close_mu;
    bool closed = false;
    std::atomic<int> waiting = 0;
    std::atomic<bool> closing = false;
    bool operating = false;  // under the js lock
    const std::shared_ptr<SidecarChains> chains = SidecarChains::create();

    std::string excubitor() const { return ctx->excubitor_url.value_or(excubitor_base_url(proc::current_env())); }

    // Marks the end of the one service operation; made and destroyed under the js lock.
    struct Operating {
        explicit Operating(Impl& impl) : impl(impl) { impl.operating = true; }
        ~Operating() { impl.operating = false; }
        Operating(const Operating&) = delete;
        Operating& operator=(const Operating&) = delete;
        Impl& impl;
    };

    // Answers when the operation has ended, or when the sidecar closes: a build must not keep Lictor alive.
    Reply operate(const ServiceOperation& operation);

    Reply handle(RequestContext& rc);
    Reply handle_collaboration(RequestContext& rc, const std::string& url, const std::string& method);
};

Reply Sidecar::Impl::operate(const ServiceOperation& operation) {
    // Dropping a declaration drops all of this session's for the service, so operations must not overlap.
    if (operating) return write_json(200, Json::object({{"ok", false}, {"reason", "operation_in_progress"}}));
    operating = true;  // before another request can look
    const auto result = rt::async([self = shared_from_this(), concordia = ctx->concordia, url = excubitor(), operation] {
        const Operating place(*self);
        return operate_service(*concordia, url, operation);
    });
    while (!closing) {
        if (const auto out = result.get_for(kClosePollMs)) return write_json(200, *out);
    }
    return error(503, "sidecar closed");
}

Reply Sidecar::Impl::handle_collaboration(RequestContext& rc, const std::string& url, const std::string& method) {
    SidecarContext& c = *ctx;
    if (!c.concordia || !c.session_id || c.session_id->empty() || !c.collaboration)
        return error(503, "collaboration_unavailable");
    if (method == "GET" && url == "/v1/collaboration") return write_json(200, c.collaboration->snapshot());
    if (method != "POST" || url == "/v1/collaboration") return error(405, "method_not_allowed");
    auto body = read_json(rc);
    if (!body.ok) return error(400, body.error);
    const Json& payload = body.value;
    if (!payload.is_object()) return error(400, "invalid_body");
    const bool answer = str::ends_with(url, "/answer");
    const std::vector<std::string> keys =
        answer ? std::vector<std::string>{"run_id", "question_id", "text", "answer_index"}
               : std::vector<std::string>{"run_id", "text"};
    const Json* answer_index = payload.find("answer_index");
    const bool indexed = answer && answer_index != nullptr;
    bool bad = false;
    for (const auto& [k, v] : payload.members())
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) bad = true;
    const Json* run_id = payload.find("run_id");
    if (!run_id || !run_id->is_string() || str::trim(run_id->as_string()).empty() ||
        str::utf16_length(run_id->as_string()) > 128)
        bad = true;
    const Json* text = payload.find("text");
    if (indexed) {
        if (text || !is_safe_integer(answer_index) || answer_index->as_number() < 0) bad = true;
    } else {
        if (!text || !text->is_string() || str::trim(text->as_string()).empty() ||
            str::utf16_length(text->as_string()) > 16000)
            bad = true;
    }
    const Json* question_id = payload.find("question_id");
    if (answer && (!is_safe_integer(question_id) || question_id->as_number() <= 0)) bad = true;
    if (bad) return error(400, "invalid_collaboration_request");
    const std::string safe_text = indexed ? "" : sanitize_delegation_prompt(text->as_string());
    if (!indexed && str::trim(safe_text).empty()) return error(400, "empty_collaboration_text");
    try {
        Json result;
        if (answer) {
            std::variant<std::string, double> a = indexed ? std::variant<std::string, double>(answer_index->as_number())
                                                          : std::variant<std::string, double>(safe_text);
            result = c.collaboration->answer(run_id->as_string(), question_id->as_number(), a);
        } else {
            result = c.collaboration->message(run_id->as_string(), safe_text);
        }
        return write_json(200, result);
    } catch (const CollaborationError& e) {
        return error(e.status(), e.what());
    } catch (...) {
        return error(502, "collaboration_outcome_unknown");
    }
}

Reply Sidecar::Impl::handle(RequestContext& rc) {
    SidecarContext& c = *ctx;
    const std::string& url = rc.path;
    const std::string& method = rc.method;

    if (method == "GET" && str::starts_with(url, kPendingStatInstructionsPath)) {
        std::optional<std::string> instructions;
        if (c.pending_stat_instructions)
            instructions = c.pending_stat_instructions->get(url.substr(std::string_view(kPendingStatInstructionsPath).size()));
        if (!instructions) return error(404, "stat_instructions_not_found");
        return write_json(200, Json::object({{"instructions", *instructions}}));
    }

    if (url == "/v1/collaboration" || url == "/v1/collaboration/message" || url == "/v1/collaboration/answer")
        return handle_collaboration(rc, url, method);

    if (const auto at = chain_path(url)) {
        const auto& [chain, call, tail] = *at;
        if (method == "GET" && tail.empty()) return Answers::reply(chains->read(chain, call, rc.raw_query));
        if (method == "POST" && tail == "cancel") return Answers::reply(chains->cancel(chain, call, rc.body));
        return error(404, "not found");
    }

    if (method == "GET" && url == "/v1/health") return write_json(200, Json::object({{"ok", true}}));
    // AIFormat RULE_SRE §2. EXCUBITOR_SERVICE_VERSION is not read: Lictor runs as a child of Concordia and
    // others, so an inherited value would be the parent service's version.
    if (method == "GET" && url == "/api/health")
        return write_json(200, Json::object({{"ok", true}, {"service", kLictorName}, {"version", kLictorVersion}}));
    if (method == "GET" && url == "/v1/version")
        return write_json(200, Json::object({{"name", kLictorName}, {"version", kLictorVersion}}));
    if (method == "GET" && url == "/v1/meta") return write_json(200, c.meta.to_json());
    if (method == "GET" && url == "/v1/concordia/session") {
        return write_json(200, Json::object({{"session_id", json_opt_string(c.session_id)},
                                             {"persona", c.meta.persona ? *c.meta.persona : Json(nullptr)},
                                             {"role_label", json_opt_string(c.role_label)},
                                             {"concordia_enabled", c.concordia != nullptr},
                                             {"discord", c.meta.discord ? c.meta.discord->to_json() : Json(nullptr)}}));
    }

    if (method == "POST" && url == "/v1/title") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto text = str_of(body.value, "text");
        if (!text) return error(400, "body.text (string) is required");
        c.title_state.manual_override = *text;
        osc::set_title(*text);
        return write_json(200, Json::object({{"ok", true}}));
    }

    if (method == "POST" && url == "/v1/title/auto") {
        c.title_state.manual_override.reset();
        osc::reset_title();
        return write_json(200, Json::object({{"ok", true}}));
    }

    if (method == "POST" && url == "/v1/keys") {
        if (!c.pty_writer) return error(503, kNoPty);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto data = str_of(body.value, "data");
        if (!data) return error(400, "body.data (string) is required");
        const std::string safe = sanitize_key_seq(*data);
        if (safe.empty()) return error(400, "data is empty after sanitization");
        c.pty_writer(safe);
        return write_json(200, Json::object({{"ok", true}, {"sent_bytes", static_cast<double>(safe.size())}}));
    }

    if (method == "POST" && url == "/v1/answer") {
        if (!c.pty_writer) return error(503, kNoPty);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Json* choice = field(body.value, "choice");
        if (!choice || !choice->is_number()) return error(400, "body.choice (number ≥ 1) is required");
        const Json* esc = field(body.value, "escape_first");
        try {
            const std::string seq = build_answer_sequence(choice->as_number(), esc && *esc == Json(true));
            c.pty_writer(seq);
            return write_json(200, Json::object({{"ok", true}, {"choice", *choice}}));
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
    }

    const bool permission_open = c.permission_hold && c.permission_hold->is_open();
    if (method == "POST" && url == "/v1/slash") {
        if (!c.pty_writer) return error(503, kNoPty);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        if (permission_open) return error(409, kPermissionPending);
        const auto raw_cmd = str_of(body.value, "cmd");
        if (!raw_cmd) return error(400, "body.cmd (string) is required");
        const auto cmd = sanitize_slash_cmd(*raw_cmd);
        if (!cmd) return error(400, "cmd must match ^[a-z][a-z0-9-]{0,40}$ (claude slash command grammar)");
        std::string line;
        const Json* args = field(body.value, "args");
        if (!args || args->is_null() || *args == Json("")) {
            line = "/" + *cmd + "\r";
        } else if (!args->is_string()) {
            return error(400, "body.args must be a string when provided");
        } else {
            const std::string a = sanitize_rename_arg(args->as_string());
            line = a.empty() ? "/" + *cmd + "\r" : "/" + *cmd + " " + a + "\r";
        }
        c.pty_writer(line);
        std::string sent = line;
        while (!sent.empty() && (sent.back() == '\r' || sent.back() == '\n' || sent.back() == ' ' || sent.back() == '\t'))
            sent.pop_back();
        return write_json(200, Json::object({{"ok", true}, {"sent", sent}}));
    }

    if (method == "POST" && url == "/v1/runtime/model-effort") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        if (permission_open) return error(409, kPermissionPending);
        const auto model = str_of(body.value, "model");
        const auto effort = str_of(body.value, "effort");
        if (!model || !effort) return error(400, "body.model and body.effort (string) are required");
        RuntimeModelEffortInput in;
        in.provider = c.meta.provider;
        in.request = {*model, *effort};
        in.write = c.pty_writer;
        in.writer_key = ctx.get();
        const auto result = apply_runtime_model_effort(in);
        if (!result.ok) {
            Json o = Json::object({{"error", result.error.value_or("")}});
            if (result.message && !result.message->empty()) o.set("message", *result.message);
            return write_json(result.status, o);
        }
        return write_json(result.status, Json::object({{"ok", true}, {"message", json_opt_string(result.message)}}));
    }

    if (method == "POST" && url == "/v1/rename") {
        if (!c.pty_writer) return error(503, kNoPty);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto text = str_of(body.value, "text");
        if (!text) return error(400, "body.text (string) is required");
        const std::string sanitized = sanitize_rename_arg(*text);
        if (sanitized.empty()) return error(400, "text is empty after sanitization");
        if (permission_open) return error(409, kPermissionPending);
        // One write so the TUI sees an atomic submission.
        c.pty_writer("/rename " + sanitized + "\r");
        return write_json(200, Json::object({{"ok", true}, {"sent", sanitized}}));
    }

    if (method == "POST" && url == "/v1/chat") {
        if (!registered(c)) return error(503, kNoConcordia);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Json& p = body.value;
        const auto channel = str_of(p, "channel");
        const auto text = str_of(p, "text");
        if (!channel || !text) return error(400, "channel and text (string) required");
        const auto author = str_of(p, "author_label");
        ConcordiaChatPayload chat;
        chat.channel = *channel;
        chat.text = *text;
        chat.author_label = author && !author->empty() ? *author : default_author_label(c);
        chat.session_id = c.session_id;
        chat.scope = str_of(p, "scope");
        if (const Json* r = field(p, "in_reply_to"); r && r->is_number()) chat.in_reply_to = r->as_number();
        chat.discord_channel_id = resolve_discord_channel_id(c, *channel);
        if (const Json* a = field(p, "attachment_paths"); a && !a->is_null()) {
            // Posting without the files would hide the mistake from the caller.
            const auto is_string = [](const Json& e) { return e.is_string(); };
            if (!a->is_array() || !std::all_of(a->items().begin(), a->items().end(), is_string))
                return error(400, "attachment_paths must be an array of strings");
            std::vector<std::string> paths;
            for (const auto& e : a->items()) paths.push_back(e.as_string());
            chat.attachment_paths = std::move(paths);
        }
        const Json reply = c.concordia->chat(chat);
        return write_json(200, reply);
    }

    if (method == "POST" && url == "/v1/report") {
        if (!registered(c)) return error(503, kNoConcordia);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto monologue = str_of(body.value, "monologue");
        if (!monologue || monologue->empty()) return error(400, "monologue (string) required");
        std::string role;
        if (const auto r = str_of(body.value, "role"); r && !r->empty()) {
            role = *r;
        } else {
            const Json* name = c.meta.persona && c.meta.persona->is_object() ? c.meta.persona->find("name") : nullptr;
            if (name && !name->is_null()) role = js::to_string(*name);
            else if (c.role_label) role = *c.role_label;
            else role = "lictor";
        }
        try {
            return write_json(200, c.concordia->report_append(*c.session_id, role, *monologue));
        } catch (const ReportNotFoundError&) {
            return error(404, "report_not_found");
        }
    }

    if (method == "POST" && url == "/v1/event") {
        if (!registered(c)) return error(503, kNoConcordia);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto kind = str_of(body.value, "kind");
        if (!kind) return error(400, "kind (string) required");
        ConcordiaEventPayload ev;
        ev.kind = *kind;
        if (const Json* pl = field(body.value, "payload")) ev.payload = *pl;
        if (const Json* ts = field(body.value, "ts"); ts && ts->is_number()) ev.ts = ts->as_number();
        return write_json(200, c.concordia->event(*c.session_id, ev, kRelayTimeoutMs));
    }

    if (method == "GET" && url == "/v1/skill") {
        if (!c.injector) return error(503, "skill injector not initialized");
        return write_json(200, Json::object({{"session_dir", c.injector->session_dir()},
                                             {"skills_dir", c.injector->skills_dir()},
                                             {"skills", json_string_array(c.injector->list())}}));
    }

    if (method == "POST" && url == "/v1/skill") {
        if (!c.injector) return error(503, "skill injector not initialized");
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto name = str_of(body.value, "name");
        const auto content = str_of(body.value, "content");
        if (!name || !content) return error(400, "name and content (string) required");
        try {
            c.injector->write_skill(*name, *content);
            return write_json(200, Json::object({{"ok", true}}));
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
    }

    if (method == "DELETE" && str::starts_with(url, "/v1/skill/")) {
        if (!c.injector) return error(503, "skill injector not initialized");
        std::string name;
        try {
            name = decode_uri_component(std::string_view(url).substr(10));
        } catch (const std::exception&) {
            return error(400, "skill name is not a valid URI component");
        }
        const bool ok = c.injector->delete_skill(name);
        return write_json(ok ? 200 : 404, Json::object({{"ok", ok}}));
    }

    if (method == "POST" && url == "/v1/lictor/task") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto branch = str_of(body.value, "branch");
        const auto desc = str_of(body.value, "desc");
        if (!branch && !desc) return error(400, "at least one of branch or desc must be a string");
        const auto repo = str_of(body.value, "repo");
        if (repo) {
            const auto added = relay_working_target(c.concordia.get(), c.session_id, *repo, branch);
            if (!added.ok) return error(added.status, added.error);
            if (desc) {
                RelayTaskOptions o;
                o.client = c.concordia.get();
                o.session_id = c.session_id;
                o.injector = c.injector.get();
                o.state = c.task_state;
                o.desc = std::optional<std::string>(*desc);
                o.source = "explicit";
                c.task_state = relay_task(o);
            }
            return write_json(200, Json::object({{"ok", true}, {"task", c.task_state.to_json()},
                                                 {"registration", added.registration}}));
        }
        RelayTaskOptions o;
        o.client = c.concordia.get();
        o.session_id = c.session_id;
        o.injector = c.injector.get();
        o.state = c.task_state;
        if (branch) o.branch = std::optional<std::string>(*branch);
        if (desc) o.desc = std::optional<std::string>(*desc);
        o.source = "explicit";
        const TaskState next = relay_task(o);
        c.task_state = next;
        return write_json(200, Json::object({{"ok", true}, {"task", next.to_json()}}));
    }

    if (method == "GET" && url == "/v1/lictor/task") return write_json(200, c.task_state.to_json());

    if (method == "GET" && url == "/v1/lictor/state") {
        return write_json(200, Json::object({{"notify", c.notify_state.to_json()},
                                             {"conflict", c.conflict_state.to_json()},
                                             {"task", c.task_state.to_json()}}));
    }

    if (method == "POST" && url == "/v1/implementation-tools/bind") {
        auto body = read_json(rc);
        const Answers answers(*chains, rc, body.value);
        if (!registered(c)) return answers.refuse(503, kNoConcordia);
        if (!body.ok) return error(400, body.error);
        const auto cwd = str_of(body.value, "cwd");
        const auto task = str_of(body.value, "task");
        if (!cwd || str::trim(*cwd).empty() || !task || str::trim(*task).empty())
            return answers.refuse(400, "non-empty cwd and task (string) required");
        if (answers.chain()) return answers.begin(binding_write_chain(c.concordia, *c.session_id, *cwd, *task));
        try {
            return write_json(200, c.concordia->bind_implementation(*c.session_id, *cwd, *task));
        } catch (const ImplementationBindProxyError& e) {
            return write_json(e.status, e.body);
        } catch (...) {
            const auto failure = unknown_implementation_bind();
            return write_json(failure.status, failure.body);
        }
    }

    if (method == "POST" && url == "/v1/implementation-tools/service") {
        auto body = read_json(rc);
        const Answers answers(*chains, rc, body.value);
        if (!registered(c)) return answers.refuse(503, kNoConcordia);
        if (!body.ok) return error(400, body.error);
        const auto code = str_of(body.value, "service_code");
        if (!code || str::trim(*code).empty()) return answers.refuse(400, "non-empty service_code (string) required");
        const auto action = str_of(body.value, "action");
        if (!action || (*action != "start" && *action != "stop" && *action != "restart"))
            return answers.refuse(400, "action must be start, stop, or restart");
        const Json* note = field(body.value, "note");
        if (note && !note->is_string()) return answers.refuse(400, "note must be a string when provided");
        if (str::utf16_length(str::trim(*code)) > kMaxServiceCode) return answers.refuse(400, "service_code must be at most 64 characters");
        ServiceOperation operation{*c.session_id, str::trim(*code), *action, std::nullopt, c.task_state.branch};
        if (note) operation.note = note->as_string();
        if (!answers.chain()) return operate(operation);
        ChainWork work = service_operate_chain(c.concordia, excubitor(), operation);
        work.run = [self = shared_from_this(), run = std::move(work.run)](ChainRun& chain) {
            if (self->operating) return chain.finish_failed("operation-in-progress", Json::object());
            const Operating place(*self);
            run(chain);
        };
        return answers.begin(std::move(work));
    }

    if (method == "POST" && url == "/v1/implementation-tools/review") {
        auto body = read_json(rc);
        const Answers answers(*chains, rc, body.value);
        if (!registered(c)) return answers.refuse(503, kNoConcordia);
        if (answers.chain()) return answers.begin(review_submit_chain(c.concordia, *c.session_id));
        return write_json(200, c.concordia->submit_implementation_review(*c.session_id));
    }

    if (method == "POST" && url == "/v1/pr/submit") {
        auto body = read_json(rc);
        const Answers answers(*chains, rc, body.value);
        if (!registered(c)) return answers.refuse(503, kNoConcordia);
        if (!body.ok) return error(400, body.error);
        const auto rp = str_of(body.value, "repo_path");
        const std::string repo_path = rp ? str::trim(*rp) : "";
        if (repo_path.empty()) return answers.refuse(400, "repo_path (string) required");
        const Json* branch = field(body.value, "branch");
        if (branch && (!branch->is_string() || str::trim(branch->as_string()).empty()))
            return answers.refuse(400, "branch must be a non-empty string when provided");
        const auto branch_name = branch ? std::optional<std::string>(str::trim(branch->as_string())) : std::nullopt;
        if (answers.chain()) return answers.begin(pr_submit_chain(c.concordia, *c.session_id, repo_path, branch_name));
        try {
            return write_json(200, c.concordia->submit_direct_local_pr(*c.session_id, repo_path, branch_name));
        } catch (const PrSubmissionUnknownError& e) {
            return error(502, e.what());
        }
    }

    // Requests that need this session's proof. The secret stays here: a wrapped
    // child asks through these routes and never sees it.
    if (method == "POST" &&
        (url == "/v1/delegation/invoke" || url == "/v1/cloud-work/runs" || url == "/v1/taskflow/tasks")) {
        if (!registered(c)) return error(503, kNoConcordia);
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        if (!body.value.is_object()) return error(400, "JSON object body required");
        try {
            const ConcordiaProxyResponse reply =
                url == "/v1/delegation/invoke" ? c.concordia->proxy_delegation_invoke(*c.session_id, body.value)
                : url == "/v1/cloud-work/runs" ? c.concordia->proxy_cloud_work_run(*c.session_id, body.value)
                                               : c.concordia->proxy_taskflow_task(*c.session_id, body.value);
            return write_json(reply.status, reply.body);
        } catch (const ConcordiaError&) {
            throw;  // answered as every relay is
        } catch (...) {
            return error(502, "concordia_proxy_failed");
        }
    }

    if (method == "GET" && str::starts_with(url, "/v1/transcript")) {
        if (!c.get_transcript) return error(503, "transcript tail not available (no Concordia / no pty for this session)");
        const auto limit_raw = str::to_number(query_param(rc, "limit").value_or("50"));
        int limit = 50;
        if (limit_raw && std::isfinite(*limit_raw))
            limit = static_cast<int>(std::max(1.0, std::min(500.0, std::floor(*limit_raw))));
        const auto raw_param = query_param(rc, "raw");
        const bool raw = raw_param == "1" || raw_param == "true";
        return write_json(200, c.get_transcript(limit, raw));
    }

    if (method == "POST" && url == "/v1/worktree") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Answers answers(*chains, rc, body.value);
        const auto parsed = structor::parse_worktree_request(without_context(body.value));
        if (!parsed.ok) return answers.refuse(400, parsed.error);
        const auto operate = [args = structor::structor_args(parsed.value)] { return structor::run_structor(args, proc::current_env()); };
        if (answers.chain()) return answers.begin(worktree_operate_chain(parsed.value.op, operate));
        const auto outcome = operate();
        Json out = Json::object({{"op", parsed.value.op}});
        const Json o = outcome.to_json();
        for (const auto& [k, v] : o.members()) out.set(k, v);
        return write_json(structor::http_status_for(outcome), out);
    }

    if (method == "POST" && url == "/v1/repin") {
        if (!c.repin_transcript) return error(503, "transcript tail not available (no Concordia / no pty for this session)");
        const RepinResult r = c.repin_transcript();
        return write_json(r.ok ? 200 : 409, Json::object({{"ok", r.ok}, {"path", json_opt_string(r.path)}}));
    }

    if (method == "GET" && str::starts_with(url, "/v1/fs/read")) {
        const Json out = fs_read(c.meta.cwd, query_param(rc, "path").value_or(""));
        return write_json(is_fs_error(out) ? 400 : 200, out);
    }
    if (method == "GET" && str::starts_with(url, "/v1/fs/list")) {
        const Json out = fs_list(c.meta.cwd, query_param(rc, "path").value_or("."));
        return write_json(is_fs_error(out) ? 400 : 200, out);
    }
    if (method == "GET" && str::starts_with(url, "/v1/fs/grep")) {
        FsGrepOptions o;
        o.path = query_param(rc, "path");
        o.flags = query_param(rc, "flags");
        const std::string cwd = c.meta.cwd;
        const std::string pattern = query_param(rc, "pattern").value_or("");
        const Json out = [&] {
            rt::Await a;  // a search may take seconds; other requests go on
            return fs_grep(cwd, pattern, o);
        }();
        return write_json(is_fs_error(out) ? 400 : 200, out);
    }

    if (method == "GET" && str::starts_with(url, "/v1/conflicts")) {
        if (!c.concordia) return error(503, kNoConcordia);
        const std::string repo = query_param(rc, "repo").value_or(c.meta.cwd);
        return write_json(200, c.concordia->conflicts(repo, query_param(rc, "branch"), c.session_id));
    }

    if (method == "POST" && url == "/v1/internal/permission-check") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto tool_name = str_of(body.value, "tool_name");
        if (!tool_name) return error(400, "tool_name (string) required");
        CheckPayload cp;
        cp.tool_name = *tool_name;
        if (const Json* ti = field(body.value, "tool_input")) cp.tool_input = *ti;
        if (const Json* pm = field(body.value, "permission_mode")) cp.permission_mode = *pm;
        if (const Json* id = field(body.value, "tool_use_id")) cp.tool_use_id = *id;
        permissions->observe_check(cp);
        return write_json(200, Json::object({{"deferred", true},
                                             {"reason", "recorded; the Notification hook reports if a human is actually asked"}}));
    }

    if (method == "POST" && url == "/v1/internal/ask-question") {
        if (!registered(c)) return write_json(200, Json::object({{"ok", true}, {"skipped", "no concordia"}}));
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Json* qs = field(body.value, "questions");
        const auto pqs = extract_pending_questions(qs ? *qs : Json());
        const std::string base_url = c.concordia->cfg.session_url();
        const std::string sid = *c.session_id;
        const http::Headers auth = c.concordia->session_auth_headers(sid);
        if (!c.ask_user_question_disabled) {
            for (const auto& pq : pqs)
                rt::spawn([base_url, sid, pq, auth] { (void)post_pending_question(base_url, sid, pq, auth); });
            return write_json(200, Json::object({{"ok", true},
                                                 {"count", static_cast<double>(pqs.size())},
                                                 {"ask_user_question_disabled", false}}));
        }
        std::vector<rt::Deferred<std::optional<double>>> posted;
        for (const auto& pq : pqs)
            posted.push_back(
                rt::async([base_url, sid, pq, auth] { return post_pending_question(base_url, sid, pq, auth); }));
        int registered_count = 0;
        for (const auto& d : posted)
            if (d.get()) ++registered_count;
        if (registered_count == 0 && !pqs.empty())
            std::fputs("lictor: ask-question early-post failed; letting the picker open (fail-open)\n", stderr);
        return write_json(200, Json::object({{"ok", true},
                                             {"count", static_cast<double>(pqs.size())},
                                             {"registered", registered_count},
                                             {"ask_user_question_disabled", registered_count > 0}}));
    }

    if (method == "POST" && url == "/v1/internal/notification") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Json* msg = field(body.value, "message");
        const auto outcome = permissions->handle_notification(msg ? *msg : Json());
        return write_json(200, Json::object({{"ok", true},
                                             {"kind", outcome.kind},
                                             {"matched", outcome.matched},
                                             {"posted", outcome.posted},
                                             {"request_id", json_opt_string(outcome.request_id)}}));
    }

    if (method == "POST" && url == "/v1/internal/send-file") {
        if (!registered(c)) return write_json(200, Json::object({{"ok", true}, {"skipped", "no concordia"}}));
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto relay =
            parse_send_file_relay(Json::object({{"tool_name", "SendUserFile"}, {"tool_input", body.value}}));
        if (!relay) return error(400, "files (non-empty string[]) required");
        ConcordiaChatPayload base;
        base.channel = "system";
        base.author_label = default_author_label(c);
        base.session_id = c.session_id;
        base.discord_channel_id = resolve_discord_channel_id(c, "session");
        try {
            ConcordiaChatPayload p = base;
            p.text = build_send_file_text(*relay);
            p.attachment_paths = relay->files;
            const Json reply = c.concordia->chat(p, kSendFileTimeoutMs);
            return write_json(200, Json::object({{"ok", true},
                                                 {"relayed", static_cast<double>(relay->files.size())},
                                                 {"message", reply}}));
        } catch (const ConcordiaError& e) {
            // Only a refusal proves that nothing was posted. Otherwise a second post could repeat the first.
            if (e.kind != ConcordiaError::Kind::rejected)
                return write_json(502, Json::object({{"ok", false},
                                                     {"error", e.kind == ConcordiaError::Kind::unavailable
                                                                   ? "concordia_unavailable"
                                                                   : "concordia_outcome_unknown"}}));
            const std::string reason = describe_send_file_relay_failure(e.what());
            try {
                ConcordiaChatPayload p = base;
                p.text = build_send_file_fallback_text(*relay, reason);
                c.concordia->chat(p);
            } catch (...) {
            }
            return write_json(502, Json::object({{"ok", false}, {"error", reason}}));
        }
    }

    if (method == "POST" && url == "/v1/internal/permission-response") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const auto request_id = str_of(body.value, "request_id");
        if (!request_id) return error(400, "request_id (string) required");
        const Json* decision = field(body.value, "decision");
        if (!decision || (*decision != Json("allow") && *decision != Json("deny") && *decision != Json("ask")))
            return error(400, "decision must be 'allow', 'deny', or 'ask'");
        const auto answered = permissions->answer(*request_id, *decision);
        if (!answered.handled) return error(404, "no pending request with that id (timed out or unknown)");
        if (answered.error) return error(503, *answered.error);
        return write_json(200, Json::object({{"ok", true}, {"via", "keystroke"}}));
    }

    if (method == "POST" && url == "/v1/internal/force-exit") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Json* imm = field(body.value, "immediate");
        const bool immediate = imm && *imm == Json(true);
        if (c.request_graceful_exit) {
            c.request_graceful_exit(immediate);
            return write_json(200, Json::object({{"ok", true}, {"mode", immediate ? "immediate" : "graceful"}}));
        }
        if (!c.force_exit) return error(503, "force-exit not available (no pty)");
        c.force_exit();
        return write_json(200, Json::object({{"ok", true}, {"mode", "immediate"}}));
    }

    if (method == "POST" && url == "/v1/shutdown") {
        auto body = read_json(rc);
        if (!body.ok) return error(400, body.error);
        const Answers answers(*chains, rc, body.value);
        if (!c.shutdown) return answers.refuse(503, "shutdown not available");
        const auto request = parse_shutdown_request(body.value);
        if (!request) return answers.refuse(400, "invalid shutdown request");
        if (answers.chain()) return answers.begin(session_shutdown_chain(c.shutdown, *request));
        // run() answers through the responder before it cleans up; the reply
        // must reach the caller before the process goes away, so the run
        // continues on its own task while this handler returns the reply.
        rt::Deferred<Json> reply;
        auto shutdown = c.shutdown;
        rt::spawn([shutdown, req = *request, reply] {
            const ShutdownResult result = shutdown->run(req, [reply](const ShutdownResult& r) {
                reply.resolve(r.to_json());
                rt::sleep_ms(200);  // let the response flush (writeJsonAndWait)
            });
            reply.resolve(result.to_json());
        });
        return write_json(200, reply.get());
    }

    return error(404, "not found");
}

void Sidecar::close() {
    if (!impl) return;
    std::lock_guard lock(impl->close_mu);
    if (impl->closed) return;
    impl->closed = true;
    impl->closing = true;
    {
        rt::JsScope js;
        impl->chains->close();
    }
    // No keystrokes from answers that arrive after the stop.
    impl->permissions->dispose();
    try {
        impl->server->close();
    } catch (...) {
    }
}

AnswerOutcome Sidecar::answer_permission(const std::string& request_id, const std::string& decision) {
    return impl->permissions->answer(request_id, Json(decision));
}

Sidecar::~Sidecar() = default;

std::shared_ptr<Sidecar> start_sidecar(std::shared_ptr<SidecarContext> ctx) {
    auto impl = std::make_shared<Sidecar::Impl>();
    impl->ctx = ctx;

    PermissionHost host;
    std::weak_ptr<SidecarContext> weak = ctx;
    host.session_id = [weak]() -> std::optional<std::string> {
        auto c = weak.lock();
        return c ? c->session_id : std::nullopt;
    };
    host.cwd = [weak]() -> std::string {
        auto c = weak.lock();
        return c ? c->meta.cwd : platform::current_dir();
    };
    host.concordia = [weak]() -> PermissionRequestFn {
        auto c = weak.lock();
        if (!c || !c->concordia) return {};
        auto client = c->concordia;
        return [client](const std::string& sid, const Json& payload) {
            client->permission_request(sid, payload.at("request_id").as_string(), payload.at("tool_name").as_string(),
                                       payload.at("tool_input"));
        };
    };
    host.pty_writer = [weak]() -> std::function<void(std::string_view)> {
        auto c = weak.lock();
        if (!c || !c->pty_writer) return {};
        auto w = c->pty_writer;
        return [w](std::string_view d) { w(std::string(d)); };
    };
    host.hold = [weak]() -> std::shared_ptr<PermissionHold> {
        auto c = weak.lock();
        return c ? c->permission_hold : nullptr;
    };
    PermissionRuntimeOptions popts;
    popts.pending = ctx->permission_pending;
    popts.audit = ctx->permission_audit;
    popts.notifications = ctx->notification_permissions;
    // The hook gives up after 3 s, so it is answered before the card is posted.
    popts.defer_post = [owner = std::weak_ptr<Sidecar::Impl>(impl)](std::function<void()> post) {
        if (auto self = owner.lock()) rt::spawn([self, post = std::move(post)] { post(); });
    };
    impl->permissions = std::make_unique<PermissionRuntime>(std::move(host), std::move(popts));

    portus::HttpServerOptions options;
    // Every method and path depth reaches handle(), which answers 404 itself
    // as the TS did. 64 KiB is enforced by read_json (400 "body too large");
    // Portus' own cap only bounds what it buffers.
    std::weak_ptr<Sidecar::Impl> wimpl = impl;
    portus::Handler h = [wimpl](RequestContext& rc) -> Reply {
        auto self = wimpl.lock();
        if (!self) return error(503, "sidecar closed");
        std::optional<WaitingPlace> place;
        if (waits_on_others(rc.method, rc.path) && !place.emplace(self->waiting)) return error(503, "relay_busy");
        rt::JsScope js;
        try {
            return self->handle(rc);
        } catch (const ConcordiaError& e) {
            return relay_error(e);
        } catch (const std::exception& e) {
            return error(500, e.what());
        } catch (...) {
            return error(500, "unknown error");
        }
    };
    for (const char* m : {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"}) {
        options.routes.emplace_back(m, "/", h);
        std::string pattern;
        for (int depth = 1; depth <= 8; ++depth) {
            pattern += "/{p" + std::to_string(depth) + "}";
            options.routes.emplace_back(m, pattern, h);
        }
    }
    options.max_body_bytes = 1024 * 1024;
    options.worker_threads = kWorkerThreads;
    // Loopback guard first, before any handler.
    options.middlewares.push_back([](RequestContext& rc, const portus::Next& next) -> Reply {
        if (!is_loopback_peer(rc.remote_addr)) return Reply(403, "{\"error\":\"loopback only\"}");
        const auto header = [&rc](const char* name) -> std::optional<std::string> {
            const std::string* value = rc.headers.find(name);
            return value ? std::optional<std::string>(*value) : std::nullopt;
        };
        if (const auto refusal = request_refusal(header("origin"), header("host"))) return error(403, *refusal);
        return next();
    });
    impl->server = std::make_unique<portus::HttpServer>(rt::loop(), std::move(options));
    auto sidecar = std::make_shared<Sidecar>();
    sidecar->impl = impl;
    sidecar->port = impl->server->listen(0, "127.0.0.1");
    return sidecar;
}

}  // namespace lictor
