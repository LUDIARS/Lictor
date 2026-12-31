// Domain: session-coordination
#include "lictor/concordia.hpp"

#include <array>
#include <condition_variable>
#include <cstdio>
#include <set>

#include "lictor/implementation_bind.hpp"
#include "lictor/pr_submit.hpp"
#include "lictor/report_append_error.hpp"
#include "lictor/session_secret.hpp"
#include "portus/event_loop.hpp"
#include "portus/ws.hpp"

namespace lictor {

namespace {
constexpr const char* kDefaultHost = "127.0.0.1";
constexpr int kSessionEndDoneTimeoutMs = 5000;
// unregister runs on the wrapper's exit path; a stuck Concordia must not keep it alive.
constexpr int kUnregisterTimeoutMs = 5000;
// Work Concordia does before it answers. Each is longer than Concordia's own limit on the same work
// (90 s for a review), so its answer arrives first.
constexpr int kTestingTimeoutMs = 5'000;
constexpr int kReviewTimeoutMs = 120'000;
constexpr int kDelegationTimeoutMs = 120'000;
constexpr int kCloudWorkTimeoutMs = 300'000;
// Concordia's loopback port (concordia.config.json binds 11111).
constexpr int kDefaultPort = 11111;

std::string enc(const std::string& s) { return str::encode_uri_component(s); }

// The requests about a registered session itself. Everything else is work Concordia does.
bool goes_to_registry(const std::string& path) {
    return path == "/v1/sessions" || path.starts_with("/v1/sessions/") || path.starts_with("/v1/stat/");
}

// Sent, but no usable answer. A read changes nothing, so it may be asked again.
ConcordiaError::Kind lost_answer(const std::string& method) {
    return method == "GET" ? ConcordiaError::Kind::unavailable : ConcordiaError::Kind::outcome_unknown;
}
}  // namespace

ConcordiaError concordia_response_error(const std::string& method, const std::string& path, int status,
                                        const std::string& body) {
    const std::string message = "Concordia " + method + " " + path + ": HTTP " + std::to_string(status) + " " +
                                str::slice_units(body, 200);
    if (status < 400 || status >= 500) return {lost_answer(method), message};
    std::string word;
    if (const auto parsed = js::parse(body); parsed && parsed->is_object()) {
        if (const Json* e = parsed->find("error"); e && e->is_string()) word = str::slice_units(e->as_string(), 200);
    }
    return {ConcordiaError::Kind::rejected, message, status, std::move(word)};
}

ConcordiaConfig load_concordia_config(const proc::Env& env) {
    auto get = [&](const char* k) -> std::optional<std::string> {
        const auto it = env.find(k);
        if (it == env.end()) return std::nullopt;
        return it->second;
    };
    ConcordiaConfig c;
    const auto host = get("CONCORDIA_HOST");
    const std::string host_trim = host ? str::trim(*host) : std::string();
    c.host = host_trim.empty() ? kDefaultHost : host_trim;
    // Number(env.CONCORDIA_PORT) || DEFAULT_PORT  (undefined -> NaN -> default; "0" -> default)
    int port = kDefaultPort;
    if (const auto raw = get("CONCORDIA_PORT")) {
        const auto n = str::to_number(*raw);
        if (n && *n == *n && *n != 0) port = static_cast<int>(*n);
    }
    c.port = port;
    c.enabled = get("LICTOR_DISABLE_CONCORDIA").value_or("") != "1";
    c.base_url = "http://" + c.host + ":" + std::to_string(c.port);
    if (const auto service = get(kRegistryServiceEnv); service && !str::trim(*service).empty()) c.registry_url = kRegistryBase;
    return c;
}

ConcordiaConfig load_concordia_config() { return load_concordia_config(proc::current_env()); }

http::Response ConcordiaClient::send(const std::string& url, const http::Request& req,
                                     const std::optional<std::string>& owner_stamp) const {
    try {
        return http::request(url, req);
    } catch (const http::NetworkError& e) {
        throw ConcordiaError(e.maybe_sent ? lost_answer(req.method) : ConcordiaError::Kind::unavailable,
                             redact_secrets(e.what(), std::array{session_secret_, owner_stamp}));
    }
}

Json ConcordiaClient::read_reply(const http::Response& res, const std::string& method, const std::string& path,
                                 bool diagnose_missing_report, const std::optional<std::string>& owner_stamp) const {
    const std::string& text = res.body;
    if (!res.ok()) {
        if (diagnose_missing_report && is_missing_report_response(res.status, text)) throw ReportNotFoundError();
        throw concordia_response_error(method, path, res.status,
                                       redact_secrets(text, std::array{session_secret_, owner_stamp}));
    }
    if (text.empty()) return Json::object();
    auto parsed = js::parse(text);
    if (!parsed) throw ConcordiaError(lost_answer(method), "Concordia " + method + " " + path + ": non-JSON response");
    return *parsed;
}

Json ConcordiaClient::fetch_json(const std::string& method, const std::string& path, const std::optional<Json>& body,
                                 int timeout_ms, bool diagnose_missing_report) {
    const bool to_registry = goes_to_registry(path);
    http::Request req;
    req.method = method;
    if (body) req.body = js::stringify(*body);
    req.headers = to_registry ? session_auth_headers() : concordia_auth_headers();
    req.timeout_ms = timeout_ms;
    return read_reply(send((to_registry ? cfg.session_url() : cfg.base_url) + path, req), method, path, diagnose_missing_report);
}

http::Headers ConcordiaClient::session_auth_headers(const std::optional<std::string>& session_id) const {
    if (session_id && session_id_ && *session_id != *session_id_) return {};
    return build_session_auth_headers(session_id_, session_secret_);
}

http::Headers ConcordiaClient::concordia_auth_headers(const std::optional<std::string>& session_id) const {
    if (!cfg.registry_url.empty()) return {};
    return session_auth_headers(session_id);
}

ConcordiaProxyResponse ConcordiaClient::proxy_session_post(const std::string& id, const std::string& path, Json payload,
                                                           const char* id_field, int timeout_ms) {
    payload.set(id_field, id);
    http::Request req;
    req.method = "POST";
    req.body = js::stringify(payload);
    req.headers = concordia_auth_headers(id);
    req.timeout_ms = timeout_ms;
    const http::Response res = send(cfg.base_url + path, req);
    const std::string text = redact_secrets(res.body, std::array{session_secret_});
    if (text.empty()) return {res.status, Json::object()};
    if (auto parsed = js::parse(text)) return {res.status, std::move(*parsed)};
    return {res.status, Json::object({{"error", str::slice_units(text, 200)}})};
}

ConcordiaProxyResponse ConcordiaClient::proxy_delegation_invoke(const std::string& id, const Json& payload) {
    return proxy_session_post(id, "/v1/delegation/invoke", payload, "parent_session_id", kDelegationTimeoutMs);
}

ConcordiaProxyResponse ConcordiaClient::proxy_cloud_work_run(const std::string& id, const Json& payload) {
    return proxy_session_post(id, "/v1/cloud-work/runs", payload, "session_id", kCloudWorkTimeoutMs);
}

ConcordiaProxyResponse ConcordiaClient::proxy_taskflow_task(const std::string& id, const Json& payload) {
    return proxy_session_post(id, "/v1/taskflow/tasks", payload, "session_id", kRelayTimeoutMs);
}

RegisteredSession ConcordiaClient::register_session(const ConcordiaSessionRegister& payload,
                                                    const std::optional<std::string>& owner_stamp) {
    if (!cfg.registry_url.empty()) {
        registered_provider_.reset();
        session_id_.reset();
        session_secret_.reset();
    }
    const std::string path = "/v1/sessions";
    http::Request req;
    req.method = "POST";
    req.body = js::stringify(payload.to_json());
    // The stamp proves the launch to Concordia; another registry has no use for it.
    if (cfg.registry_url.empty()) req.headers = build_register_headers(payload.metadata, owner_stamp);
    const Json res = read_reply(send(cfg.session_url() + path, req, owner_stamp), req.method, path, false, owner_stamp);
    const Json* secret = res.find("session_secret");
    auto credential = normalize_session_secret(secret && secret->is_string() ? std::optional(secret->as_string()) : std::nullopt);
    if (!cfg.registry_url.empty()) {
        const auto* session = res.find("session");
        const auto* id = session && session->is_object() ? session->find("id") : nullptr;
        const auto* provider = id ? session->find("provider") : nullptr;
        if (payload.id.empty() || !id || *id != Json(payload.id) || !credential || (provider && *provider != Json(payload.provider)))
            throw ConcordiaError(ConcordiaError::Kind::outcome_unknown, "registry did not confirm the requested session");
        registered_provider_ = std::make_shared<const std::string>(payload.provider);
    }
    session_id_ = payload.id;
    session_secret_ = std::move(credential);
    RegisteredSession out;
    out.id = payload.id;
    const Json* persona = res.find("persona");
    if (persona && !persona->is_null()) out.persona = *persona;
    const Json* role = nullptr;
    if (const Json* s = res.find("session"); s && s->is_object()) {
        if (const Json* m = s->find("metadata"); m && m->is_object()) {
            const Json* r = m->find("role_label");
            if (r && !r->is_null()) role = r;
        }
    }
    if (!role && out.persona && out.persona->is_object()) {
        const Json* r = out.persona->find("role_label");
        if (r && !r->is_null()) role = r;
    }
    if (role) out.role_label = role->is_string() ? role->as_string() : js::stringify(*role);
    return out;
}

std::optional<Json> ConcordiaClient::unregister(const std::string& id) {
    if (session_id_ == id) registered_provider_.reset();
    // Best-effort — server may already have GC'd if WS connection dropped.
    try {
        return fetch_json("DELETE", "/v1/sessions/" + enc(id), std::nullopt, kUnregisterTimeoutMs);
    } catch (...) {
        return std::nullopt;
    }
}

void ConcordiaClient::report_session_end_done(const std::string& id) {
    fetch_json("POST", "/v1/sessions/" + enc(id) + "/session-end-done", Json::object(), kSessionEndDoneTimeoutMs);
}

void ConcordiaClient::report_launch_stage(const std::string& id, const Json& body) {
    fetch_json("POST", "/v1/sessions/" + enc(id) + "/launch-stage", body, kSessionEndDoneTimeoutMs);
}

void ConcordiaClient::patch_session(const std::string& id, const SessionPatch& patch, int timeout_ms) {
    fetch_json("PATCH", "/v1/sessions/" + enc(id), patch.to_json(), timeout_ms);
}

Json ConcordiaClient::add_working_target(const std::string& id, const std::string& repo, const std::string& branch) {
    return fetch_json("PATCH", "/v1/sessions/" + enc(id) + "/working-targets",
                      Json::object({{"add", Json::object({{"repo", repo}, {"branch", branch}})}}), kRelayTimeoutMs);
}

PendingTasksResponse ConcordiaClient::pending_tasks(const std::string& id) {
    const Json res = fetch_json("GET", "/v1/sessions/" + enc(id) + "/pending-tasks");
    PendingTasksResponse out;
    for (const auto& t : res.at("tasks").items()) out.tasks.push_back(t);
    return out;
}

void ConcordiaClient::stat(const std::string& id, const Json& payload) {
    fetch_json("POST", "/v1/stat/" + enc(id), Json::object({{"payload", payload}}));
}

Json ConcordiaClient::chat(const ConcordiaChatPayload& payload, int timeout_ms) {
    return fetch_json("POST", "/v1/chat", payload.to_json(), timeout_ms);
}

DiscordChannels ConcordiaClient::discord_channels(const std::string& id) {
    return DiscordChannels::from_json(fetch_json("GET", "/v1/sessions/" + enc(id) + "/discord-channels"));
}

Json ConcordiaClient::report_append(const std::string& id, const std::string& role, const std::string& monologue) {
    return fetch_json("POST", "/v1/reports/" + enc(id) + "/append",
                      Json::object({{"role", role}, {"monologue", monologue}}), kRelayTimeoutMs, true);
}

Json ConcordiaClient::event(const std::string& id, const ConcordiaEventPayload& payload, int timeout_ms) {
    return fetch_json("POST", "/v1/sessions/" + enc(id) + "/event", payload.to_json(), timeout_ms);
}

Json ConcordiaClient::inquiry(const ConcordiaInquiryPayload& payload) {
    return fetch_json("POST", "/v1/inquiry", payload.to_json());
}

Json ConcordiaClient::bind_implementation(const std::string& id, const std::string& cwd, const std::string& task) {
    return request_implementation_bind(cfg.base_url, id, cwd, task, concordia_auth_headers(id));
}

Json ConcordiaClient::testing_claim(const std::string& id, const std::string& service,
                                    const std::optional<std::string>& branch, const std::string& note) {
    return fetch_json("POST", "/v1/testing/claim",
                      Json::object({{"session_id", id}, {"service", service}, {"branch", json_opt_string(branch)}, {"note", note}}),
                      kTestingTimeoutMs);
}

void ConcordiaClient::testing_release(const std::string& id, const std::string& service) {
    fetch_json("POST", "/v1/testing/release", Json::object({{"session_id", id}, {"service", service}}), kTestingTimeoutMs);
}

Json ConcordiaClient::submit_implementation_review(const std::string& id) {
    return fetch_json("POST", "/v1/implementation-tools/review", Json::object({{"session_id", id}}), kReviewTimeoutMs);
}

Json ConcordiaClient::submit_direct_local_pr(const std::string& id, const std::string& repo_path,
                                             const std::optional<std::string>& branch) {
    return request_direct_local_pr(cfg.base_url, id, repo_path, branch, concordia_auth_headers(id));
}

Json ConcordiaClient::permission_request(const std::string& id, const std::string& request_id,
                                         const std::string& tool_name, const Json& tool_input) {
    return fetch_json("POST", "/v1/sessions/" + enc(id) + "/permission-request",
                      Json::object({{"request_id", request_id}, {"tool_name", tool_name}, {"tool_input", tool_input}}), kRelayTimeoutMs);
}

Json ConcordiaClient::conflicts(const std::string& repo, const std::optional<std::string>& branch,
                                const std::optional<std::string>& exclude_session) {
    std::string q = "repo=" + str::form_encode(repo);
    if (branch && !branch->empty()) q += "&branch=" + str::form_encode(*branch);
    if (exclude_session && !exclude_session->empty()) q += "&exclude_session=" + str::form_encode(*exclude_session);
    return fetch_json("GET", "/v1/monitor/conflicts?" + q, std::nullopt, kRelayTimeoutMs);
}

std::shared_ptr<LivenessHandle> ConcordiaClient::open_liveness(const std::string& id,
                                                               const std::optional<std::string>& enrollment,
                                                               WsMessageHandler on_message,
                                                               std::function<void()> on_disconnect) {
    return LivenessHandle::create(cfg, id, enrollment, std::move(on_message), std::move(on_disconnect));
}

std::string build_liveness_url(const std::string& host, int port, const std::string& session_id,
                               const std::optional<std::string>& enrollment) {
    std::string q = "session=" + str::form_encode(session_id);
    if (enrollment && !enrollment->empty()) q += "&enrollment=" + str::form_encode(*enrollment);
    return "ws://" + host + ":" + std::to_string(port) + "/ws?" + q;
}

bool is_terminal_liveness_close(int code) {
    // Concordia uses WebSocket policy violation for a missing or invalid enrollment.
    return code == 1008;
}

// ---------------------------------------------------------------------------
// LivenessHandle. Socket callbacks arrive on the loop thread; handler code runs
// in order through a SerialQueue under the js lock.

struct LivenessHandle::State {
    ConcordiaConfig cfg;
    std::string session_id;
    std::optional<std::string> enrollment;
    WsMessageHandler on_message;
    std::function<void()> on_disconnect;

    std::mutex mu;
    std::condition_variable cv;
    std::shared_ptr<portus::WebSocket> ws;
    bool closed = false;
    int retry_ms = 1000;
    rt::TimerId timer = 0;
    std::uint64_t open_generation = 0;  // bumps whenever waiters are settled
    bool last_settle_opened = false;
    rt::SerialQueue events;
};

std::shared_ptr<LivenessHandle> LivenessHandle::create(ConcordiaConfig cfg, std::string session_id,
                                                       std::optional<std::string> enrollment,
                                                       WsMessageHandler on_message,
                                                       std::function<void()> on_disconnect) {
    std::shared_ptr<LivenessHandle> h(new LivenessHandle());
    h->st_ = std::make_shared<State>();
    h->st_->cfg = std::move(cfg);
    h->st_->session_id = std::move(session_id);
    h->st_->enrollment = std::move(enrollment);
    h->st_->on_message = std::move(on_message);
    h->st_->on_disconnect = std::move(on_disconnect);
    h->connect();
    return h;
}

bool LivenessHandle::is_open() const {
    std::lock_guard lock(st_->mu);
    return st_->ws && st_->ws->ready_state() == portus::WebSocket::OPEN;
}

bool LivenessHandle::when_open(int timeout_ms) {
    if (is_open()) return true;
    rt::Await a;
    std::unique_lock lock(st_->mu);
    if (st_->closed) return false;
    const auto gen = st_->open_generation;
    if (!st_->cv.wait_for(lock, std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms),
                          [&] { return st_->open_generation != gen; }))
        return false;
    return st_->last_settle_opened;
}

void LivenessHandle::settle_open_waiters(bool opened) {
    std::lock_guard lock(st_->mu);
    ++st_->open_generation;
    st_->last_settle_opened = opened;
    st_->cv.notify_all();
}

void LivenessHandle::close() {
    std::shared_ptr<portus::WebSocket> ws;
    rt::TimerId timer = 0;
    {
        std::lock_guard lock(st_->mu);
        st_->closed = true;
        ++st_->open_generation;
        st_->last_settle_opened = false;
        st_->cv.notify_all();
        timer = st_->timer;
        st_->timer = 0;
        ws = std::move(st_->ws);
    }
    if (timer) rt::clear_timer(timer);
    if (ws) {
        try {
            ws->close();
        } catch (...) {
        }
    }
}

void LivenessHandle::connect() {
    {
        std::lock_guard lock(st_->mu);
        if (st_->closed) return;
    }
    const std::string url = build_liveness_url(st_->cfg.host, st_->cfg.port, st_->session_id, st_->enrollment);
    std::weak_ptr<LivenessHandle> weak = weak_from_this();
    auto st = st_;
    // connect_websocket and callback setup happen on the loop thread.
    rt::loop().post([weak, st, url] {
        std::shared_ptr<portus::WebSocket> ws;
        try {
            ws = portus::connect_websocket(rt::loop(), url);
        } catch (...) {
            st->events.push([weak] {
                if (auto self = weak.lock()) self->schedule_reconnect();
            });
            return;
        }
        {
            std::lock_guard lock(st->mu);
            if (st->closed) {
                ws->terminate();
                return;
            }
            st->ws = ws;
        }
        std::weak_ptr<portus::WebSocket> wws = ws;
        ws->on_open = [weak, st] {
            st->events.push([weak, st] {
                {
                    std::lock_guard lock(st->mu);
                    st->retry_ms = 1000;
                }
                if (auto self = weak.lock()) self->settle_open_waiters(true);
            });
        };
        ws->on_close = [weak, st, wws](int code, std::string_view) {
            st->events.push([weak, st, wws, code] {
                {
                    std::lock_guard lock(st->mu);
                    if (st->ws == wws.lock()) st->ws.reset();
                }
                auto self = weak.lock();
                if (!self) return;
                self->settle_open_waiters(false);
                if (st->on_disconnect) st->on_disconnect();
                if (is_terminal_liveness_close(code)) {
                    {
                        std::lock_guard lock(st->mu);
                        st->closed = true;
                    }
                    std::fputs(
                        "lictor: Concordia WebSocket authentication failed; reconnect disabled for this session.\n",
                        stderr);
                    return;
                }
                bool closed;
                {
                    std::lock_guard lock(st->mu);
                    closed = st->closed;
                }
                if (!closed) self->schedule_reconnect();
            });
        };
        ws->on_error = [](const std::string&) {
            // Will also fire close — let close handle reconnect.
        };
        if (st->on_message) {
            ws->on_message = [st](std::string_view data, bool) {
                std::string raw(data);
                st->events.push([st, raw = std::move(raw)] {
                    if (!st->on_message) return;
                    // Malformed messages are dropped silently.
                    if (auto parsed = js::parse(raw)) {
                        try {
                            st->on_message(*parsed);
                        } catch (...) {
                        }
                    }
                });
            };
        }
    });
}

void LivenessHandle::schedule_reconnect() {
    int delay;
    {
        std::lock_guard lock(st_->mu);
        if (st_->closed) return;
        delay = st_->retry_ms;
        st_->retry_ms = std::min(st_->retry_ms * 2, 30000);
    }
    std::weak_ptr<LivenessHandle> weak = weak_from_this();
    auto st = st_;
    const rt::TimerId id = rt::set_timeout(delay, [weak, st] {
        {
            std::lock_guard lock(st->mu);
            st->timer = 0;
        }
        if (auto self = weak.lock()) self->connect();
    });
    std::lock_guard lock(st_->mu);
    st_->timer = id;
}

std::shared_ptr<LivenessHandle> open_liveness(const ConcordiaConfig& cfg, const std::string& id,
                                              const std::optional<std::string>& enrollment,
                                              WsMessageHandler on_message) {
    return LivenessHandle::create(cfg, id, enrollment, std::move(on_message), {});
}

}  // namespace lictor
