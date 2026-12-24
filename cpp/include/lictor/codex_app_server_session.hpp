// Domain: codex-runtime-bridge
#pragma once
// src/codex-app-server-session.ts — start a Codex App Server session, run a
// delegation turn on it, close it.
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/codex_app_server_client.hpp"
#include "lictor/codex_launch_policy.hpp"
#include "lictor/codex_session_bootstrap.hpp"
#include "lictor/http.hpp"
#include "lictor/process.hpp"
#include "lictor/transcript_sink.hpp"

namespace lictor {

struct CodexAppServerSession {
    std::shared_ptr<CodexAppServerClient> client;
    std::shared_ptr<TranscriptFrameSink> sink;
    CodexSessionIdentity identity;
    // CodexSandboxMode ("read-only" | "workspace-write" | "danger-full-access") for
    // delegated turns' sandboxPolicy. nullopt is the legacy workspace-write.
    std::optional<CodexSandboxMode> sandbox;
};

struct StartCodexAppServerSessionOptions {
    std::string binary;
    std::string cwd;
    proc::Env env;
    std::optional<std::string> concordia_base_url;
    http::HeaderProvider concordia_headers;
    std::optional<std::string> lictor_session_id;
    std::shared_ptr<TranscriptFrameSink> sink;  // null: an OrderedTranscriptSink to Concordia
    std::string lictor_version;
    std::optional<int> request_timeout_ms;
    std::optional<int> transcript_timeout_ms;
    std::optional<int> transcript_max_attempts;
    std::optional<int> transcript_retry_base_ms;
    std::optional<int> transcript_max_queue;
    std::function<void(const std::string&)> on_diagnostic;
    std::function<std::shared_ptr<proc::Child>()> spawn_process;
    // The sandbox Cc chose (LICTOR_CODEX_SANDBOX). nullopt keeps workspace-write.
    std::optional<CodexSandboxMode> sandbox;
    // `-c` etc. passed to `app-server` (model / node_repl off).
    std::vector<std::string> config_args;
};

struct RunCodexDelegationOptions {
    std::string prompt;
    std::string cwd;
    std::optional<int> turn_timeout_ms;  // default 4 h
};

// "codex_turn_start_failed" | "codex_turn_failed" | "codex_thread_mismatch" | "codex_turn_timeout"
class CodexDelegationError : public std::runtime_error {
public:
    CodexDelegationError(std::string code, const std::string& message, std::exception_ptr cause = nullptr)
        : std::runtime_error(message), code_(std::move(code)), cause_(std::move(cause)) {}
    const std::string& code() const { return code_; }
    const std::exception_ptr& cause() const { return cause_; }
    const char* name() const { return "CodexDelegationError"; }

private:
    std::string code_;
    std::exception_ptr cause_;
};

CodexAppServerSession start_codex_app_server_session(const StartCodexAppServerSessionOptions& options);
void run_codex_delegation_turn(const CodexAppServerSession& session, const RunCodexDelegationOptions& options);
// Flushes the sink, closes the client, then rethrows the flush failure if any.
void close_codex_app_server_session(const CodexAppServerSession& session);
// turn/start sandboxPolicy.
Json turn_sandbox_policy(const std::optional<CodexSandboxMode>& sandbox, const std::string& cwd);

}  // namespace lictor
