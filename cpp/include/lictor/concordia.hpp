// Domain: session-coordination
#pragma once
// src/concordia.ts: Concordia HTTP client and the /ws liveness socket.
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "lictor/concordia_types.hpp"
#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor {

// How long the sidecar waits for one Concordia call it relays (spec/interface/sidecar-relay.md).
// Past it the outcome is unknown: the request may still take effect, so it is not sent again.
inline constexpr int kRelayTimeoutMs = 2'000;

struct ConcordiaConfig {
    std::string host;
    int port = 0;
    std::string base_url;
    bool enabled = true;
    // Where this session is registered: its events, questions, transcript and deliveries. Empty: Concordia.
    std::string registry_url;

    const std::string& session_url() const { return registry_url.empty() ? base_url : registry_url; }
};

// The base of a registry reached over the registry link (link/client.hpp), not over HTTP.
inline constexpr const char* kRegistryBase = "registry:";
// The registry's service code. Unset: sessions are registered at Concordia.
inline constexpr const char* kRegistryServiceEnv = "LICTOR_REGISTRY_SERVICE";

ConcordiaConfig load_concordia_config(const proc::Env& env);
ConcordiaConfig load_concordia_config();  // process.env

struct RegisteredSession {
    std::string id;
    std::optional<Json> persona;
    std::optional<std::string> role_label;
};

// Thrown by every ConcordiaClient call on HTTP failure ("Concordia <M> <path>: HTTP ...").
class ConcordiaError : public std::runtime_error {
public:
    enum class Kind {
        rejected,         // Concordia answered 4xx
        unavailable,      // nothing was done: no connection, or a read without an answer
        outcome_unknown,  // sent, but no usable answer: it may have taken effect
    };
    ConcordiaError(Kind kind, const std::string& message, int status = 0, std::string word = "")
        : std::runtime_error(message), kind(kind), status(status), word(std::move(word)) {}
    const Kind kind;
    const int status;        // the 4xx of a rejection, otherwise 0
    const std::string word;  // the `error` of a rejection, or ""
};

// The error for a non-2xx answer to `method` `path`.
ConcordiaError concordia_response_error(const std::string& method, const std::string& path, int status,
                                        const std::string& body);

using WsMessageHandler = std::function<void(const Json& msg)>;

// An upstream reply passed on to the sidecar's caller as is.
struct ConcordiaProxyResponse {
    int status = 0;
    Json body;
};

class LivenessHandle;

// Use it only while holding the js lock.
class ConcordiaClient {
public:
    explicit ConcordiaClient(ConcordiaConfig cfg) : cfg(std::move(cfg)) {}
    const ConcordiaConfig cfg;
    std::weak_ptr<const std::string> registered_provider(const std::string& id) const {
        if (session_id_ != id || !session_secret_) return {};
        return registered_provider_;
    }

    // owner_stamp is sent only when the metadata has no concordia_spawn_id. Keeps
    // the session_secret of the reply for the requests that follow.
    RegisteredSession register_session(const ConcordiaSessionRegister& payload,
                                       const std::optional<std::string>& owner_stamp = std::nullopt);
    // The session id and secret headers of the registered session. Empty when
    // Concordia issued no secret or session_id is another session's.
    http::Headers session_auth_headers(const std::optional<std::string>& session_id = std::nullopt) const;
    // The same for a request that goes to Concordia whatever the registry is. Empty when the session is
    // registered elsewhere: that secret is not Concordia's to see.
    http::Headers concordia_auth_headers(const std::optional<std::string>& session_id = std::nullopt) const;
    std::optional<Json> unregister(const std::string& id);  // nullopt on any failure
    void report_session_end_done(const std::string& id);
    // How far the launch of this session has come. Only a registry that launched it has this endpoint.
    void report_launch_stage(const std::string& id, const Json& body);
    void patch_session(const std::string& id, const SessionPatch& patch, int timeout_ms = 0);
    Json add_working_target(const std::string& id, const std::string& repo, const std::string& branch);
    PendingTasksResponse pending_tasks(const std::string& id);
    void stat(const std::string& id, const Json& payload);
    Json chat(const ConcordiaChatPayload& payload, int timeout_ms = kRelayTimeoutMs);
    DiscordChannels discord_channels(const std::string& id);
    Json report_append(const std::string& id, const std::string& role, const std::string& monologue);
    Json event(const std::string& id, const ConcordiaEventPayload& payload, int timeout_ms = 0);
    Json inquiry(const ConcordiaInquiryPayload& payload);
    Json bind_implementation(const std::string& id, const std::string& cwd, const std::string& task);
    // Declares a test of a service / drops this session's declaration. POST /v1/testing/{claim,release}
    Json testing_claim(const std::string& id, const std::string& service, const std::optional<std::string>& branch,
                       const std::string& note);
    void testing_release(const std::string& id, const std::string& service);
    Json submit_implementation_review(const std::string& id);
    Json submit_direct_local_pr(const std::string& id, const std::string& repo_path, const std::optional<std::string>& branch);
    Json permission_request(const std::string& id, const std::string& request_id, const std::string& tool_name,
                            const Json& tool_input);
    Json conflicts(const std::string& repo, const std::optional<std::string>& branch,
                   const std::optional<std::string>& exclude_session);

    // Requests an AI in this session makes through the sidecar: this session's id
    // overwrites whatever the caller put there. The upstream status is passed on.
    ConcordiaProxyResponse proxy_delegation_invoke(const std::string& id, const Json& payload);
    ConcordiaProxyResponse proxy_cloud_work_run(const std::string& id, const Json& payload);
    ConcordiaProxyResponse proxy_taskflow_task(const std::string& id, const Json& payload);

    std::shared_ptr<LivenessHandle> open_liveness(const std::string& id, const std::optional<std::string>& enrollment,
                                                  WsMessageHandler on_message = {},
                                                  std::function<void()> on_disconnect = {});

    // fetchJson: body nullopt = no body. timeout_ms 0 = none.
    Json fetch_json(const std::string& method, const std::string& path, const std::optional<Json>& body = std::nullopt,
                    int timeout_ms = 0, bool diagnose_missing_report = false);

private:
    http::Response send(const std::string& url, const http::Request& req,
                        const std::optional<std::string>& owner_stamp = std::nullopt) const;
    Json read_reply(const http::Response& res, const std::string& method, const std::string& path,
                    bool diagnose_missing_report, const std::optional<std::string>& owner_stamp = std::nullopt) const;
    ConcordiaProxyResponse proxy_session_post(const std::string& id, const std::string& path, Json payload,
                                              const char* id_field, int timeout_ms);

    std::shared_ptr<const std::string> registered_provider_;
    std::optional<std::string> session_id_;
    std::optional<std::string> session_secret_;  // memory only: never log or return it
};

std::string build_liveness_url(const std::string& host, int port, const std::string& session_id,
                               const std::optional<std::string>& enrollment);
bool is_terminal_liveness_close(int code);

class LivenessHandle : public std::enable_shared_from_this<LivenessHandle> {
public:
    // Use ConcordiaClient::open_liveness / open_liveness(); construction starts the connection.
    static std::shared_ptr<LivenessHandle> create(ConcordiaConfig cfg, std::string session_id,
                                                  std::optional<std::string> enrollment, WsMessageHandler on_message,
                                                  std::function<void()> on_disconnect);
    bool is_open() const;
    // true once open; false when the current attempt closes, the handle closes, or after timeout_ms.
    bool when_open(int timeout_ms);
    void close();

    struct State;

private:
    LivenessHandle() = default;
    void connect();
    void schedule_reconnect();
    void settle_open_waiters(bool opened);

    std::shared_ptr<State> st_;
};

std::shared_ptr<LivenessHandle> open_liveness(const ConcordiaConfig& cfg, const std::string& id,
                                              const std::optional<std::string>& enrollment,
                                              WsMessageHandler on_message = {});

}  // namespace lictor
