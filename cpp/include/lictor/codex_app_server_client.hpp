// Domain: codex-runtime-bridge
#pragma once
// src/codex-app-server-client.ts — JSONL JSON-RPC client for one local
// `codex app-server` process (stdio).
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor {

struct CodexRpcNotification {
    std::string method;
    Json params;
};

struct CodexRpcServerRequest {
    Json id;  // number | string
    std::string method;
    Json params;
};

// Returns the result (nullopt = undefined, the "result" key is then omitted);
// throw to answer with a JSON-RPC error. May block (await).
using CodexServerRequestHandler = std::function<std::optional<Json>(const CodexRpcServerRequest&)>;

// "codex_app_server_start_failed" | "codex_app_server_protocol_error" |
// "codex_app_server_request_failed" | "codex_app_server_timeout" | "codex_app_server_closed"
class CodexAppServerError : public std::runtime_error {
public:
    CodexAppServerError(std::string code, const std::string& message, std::exception_ptr cause = nullptr)
        : std::runtime_error(message), code_(std::move(code)), cause_(std::move(cause)) {}
    const std::string& code() const { return code_; }
    const std::exception_ptr& cause() const { return cause_; }
    const char* name() const { return "CodexAppServerError"; }

private:
    std::string code_;
    std::exception_ptr cause_;
};

struct CodexAppServerClientOptions {
    std::optional<int> request_timeout_ms;  // default 30000
    std::function<void(const std::string&)> on_diagnostic;
    CodexServerRequestHandler server_request_handler;  // default: decline everything known
};

struct SpawnCodexAppServerOptions : CodexAppServerClientOptions {
    std::string binary;
    std::string cwd;
    proc::Env env;
    // Settings appended after `app-server` (`-c key=value` / `--enable` / `--disable`).
    std::vector<std::string> config_args;
    // Test seam: start the process yourself (pipes on, not started yet).
    std::function<std::shared_ptr<proc::Child>()> spawn_process;
};

class CodexAppServerClient {
public:
    // Takes a child whose callbacks are not set and that is not started yet.
    // child may be null with start_error set: the process failed to start
    // (the TS 'error' event), and every call rejects with that failure.
    CodexAppServerClient(std::shared_ptr<proc::Child> child, const CodexAppServerClientOptions& options,
                         std::exception_ptr start_error = nullptr);
    ~CodexAppServerClient();
    CodexAppServerClient(const CodexAppServerClient&) = delete;
    CodexAppServerClient& operator=(const CodexAppServerClient&) = delete;

    // Throws CodexAppServerError (start_failed) for unsafe Windows arguments.
    static std::shared_ptr<CodexAppServerClient> spawn(const SpawnCodexAppServerOptions& options);

    // Promise-returning request; request() awaits it.
    rt::Deferred<Json> request_async(const std::string& method, const Json& params = Json::object());
    Json request(const std::string& method, const Json& params = Json::object());
    // Throws when the server is not available.
    void notify(const std::string& method, const Json& params = Json::object());
    // Returns the unsubscribe function.
    std::function<void()> on_notification(std::function<void(const CodexRpcNotification&)> listener);
    rt::Deferred<CodexRpcNotification> wait_for_notification(const std::string& method,
                                                             std::optional<int> timeout_ms = std::nullopt);
    void close(std::optional<int> timeout_ms = std::nullopt);  // default 5000
    void terminate();

    struct State;

private:
    std::shared_ptr<State> s_;
};

}  // namespace lictor
