// Domain: codex-runtime-bridge
#pragma once
// src/codex-session-bootstrap.ts — initialize App Server, validate auth, bind a
// thread, then persist the seq=0 binding frame.
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>

#include "lictor/codex_app_server_client.hpp"
#include "lictor/transcript_sink.hpp"

namespace lictor {

// "codex_auth_required" | "codex_thread_start_failed" | "codex_binding_persist_failed"
class CodexBootstrapError : public std::runtime_error {
public:
    CodexBootstrapError(std::string code, const std::string& message, std::exception_ptr cause = nullptr)
        : std::runtime_error(message), code_(std::move(code)), cause_(std::move(cause)) {}
    const std::string& code() const { return code_; }
    const std::exception_ptr& cause() const { return cause_; }
    const char* name() const { return "CodexBootstrapError"; }

private:
    std::string code_;
    std::exception_ptr cause_;
};

struct CodexSessionIdentity {
    std::string thread_id;
    std::string session_id;
    std::string auth_type;  // "apiKey" | "chatgpt" | "amazonBedrock"
    std::optional<std::string> plan_type;
};

struct BootstrapCodexSessionOptions {
    std::string cwd;
    std::optional<std::string> client_name;   // default "lictor"
    std::optional<std::string> client_title;  // default "Lictor"
    std::string client_version;
    std::optional<std::string> service_name;     // default "lictor"
    std::optional<std::string> approval_policy;  // default "never"
    std::optional<std::string> sandbox;          // default "workspace-write"
    std::optional<int> notification_timeout_ms;
};

// Throws CodexAppServerError / CodexBootstrapError.
CodexSessionIdentity bootstrap_codex_session(CodexAppServerClient& client, TranscriptFrameSink& sink,
                                             const BootstrapCodexSessionOptions& options);

}  // namespace lictor
