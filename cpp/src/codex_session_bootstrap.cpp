// Domain: codex-runtime-bridge
// src/codex-session-bootstrap.ts
#include "lictor/codex_session_bootstrap.hpp"

namespace lictor {

namespace {

std::exception_ptr as_error(std::exception_ptr e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception&) {
        return e;
    } catch (...) {
        return std::make_exception_ptr(std::runtime_error("unknown error"));
    }
}

bool is_nonempty_string(const Json* v) { return v && v->is_string() && !v->as_string().empty(); }

// AccountSchema (discriminated union on "type"); the account object or nullopt when invalid.
bool valid_account(const Json& a) {
    if (!a.is_object()) return false;
    const Json* type = a.find("type");
    if (!type || !type->is_string()) return false;
    const std::string& t = type->as_string();
    if (t == "apiKey" || t == "amazonBedrock") return true;
    if (t == "chatgpt") {
        const Json* email = a.find("email");
        const Json* plan = a.find("planType");
        return email && (email->is_string() || email->is_null()) && plan && plan->is_string();
    }
    return false;
}

// AccountResponseSchema: { account?: Account | null, requiresOpenaiAuth: boolean }
bool valid_account_response(const Json& r) {
    if (!r.is_object()) return false;
    if (const Json* account = r.find("account"); account && !account->is_null() && !valid_account(*account))
        return false;
    const Json* requires_auth = r.find("requiresOpenaiAuth");
    return requires_auth && requires_auth->is_bool();
}

// ThreadStartResponseSchema: { thread: { id: string(min 1), sessionId: string(min 1) } }
bool valid_thread_start_response(const Json& r) {
    if (!r.is_object()) return false;
    const Json* thread = r.find("thread");
    return thread && thread->is_object() && is_nonempty_string(thread->find("id")) &&
           is_nonempty_string(thread->find("sessionId"));
}

// ThreadStartedParamsSchema: { thread: { id: string(min 1) } }
bool valid_thread_started_params(const Json& p) {
    if (!p.is_object()) return false;
    const Json* thread = p.find("thread");
    return thread && thread->is_object() && is_nonempty_string(thread->find("id"));
}

}  // namespace

CodexSessionIdentity bootstrap_codex_session(CodexAppServerClient& client, TranscriptFrameSink& sink,
                                             const BootstrapCodexSessionOptions& options) {
    client.request("initialize", Json::object({{"clientInfo", Json::object({
                                                                  {"name", options.client_name.value_or("lictor")},
                                                                  {"title", options.client_title.value_or("Lictor")},
                                                                  {"version", options.client_version},
                                                              })}}));
    client.notify("initialized", Json::object());

    const Json account_raw = client.request("account/read", Json::object({{"refreshToken", false}}));
    if (!valid_account_response(account_raw)) {
        throw CodexAppServerError("codex_app_server_protocol_error", "account/read returned an invalid response");
    }
    const Json* account_p = account_raw.find("account");
    const bool has_account = account_p && !account_p->is_null();
    if (!has_account && account_raw.at("requiresOpenaiAuth").as_bool()) {
        throw CodexBootstrapError("codex_auth_required",
                                  "Codex authentication is required; run `codex login` before starting Lictor");
    }
    if (!has_account) {
        throw CodexBootstrapError("codex_auth_required", "Codex account state is unavailable");
    }
    const Json account = *account_p;

    // Not awaited yet: a rejection of the waiter is dropped on the failure paths.
    const auto started_notification = client.wait_for_notification("thread/started", options.notification_timeout_ms);
    Json thread_raw;
    try {
        thread_raw = client.request("thread/start", Json::object({
                                                        {"cwd", options.cwd},
                                                        {"approvalPolicy", options.approval_policy.value_or("never")},
                                                        {"sandbox", options.sandbox.value_or("workspace-write")},
                                                        {"serviceName", options.service_name.value_or("lictor")},
                                                    }));
    } catch (...) {
        throw CodexBootstrapError("codex_thread_start_failed", "Codex thread/start failed",
                                  as_error(std::current_exception()));
    }
    if (!valid_thread_start_response(thread_raw)) {
        throw CodexBootstrapError("codex_thread_start_failed",
                                  "Codex thread/start response omitted thread.id or thread.sessionId");
    }

    const CodexRpcNotification notification = started_notification.get();
    if (!valid_thread_started_params(notification.params)) {
        throw CodexBootstrapError("codex_thread_start_failed", "Codex thread/started notification was invalid");
    }
    const Json& thread = thread_raw.at("thread");
    const std::string thread_id = thread.at("id").as_string();
    const std::string session_id = thread.at("sessionId").as_string();
    if (notification.params.at("thread").at("id").as_string() != thread_id) {
        throw CodexBootstrapError("codex_thread_start_failed",
                                  "Codex thread/start response and thread/started notification disagreed");
    }

    try {
        sink.post("raw",
                  Json::object({{"type", "codex_session_bound"},
                                {"codex_thread_id", thread_id},
                                {"codex_session_id", session_id},
                                {"transport", "app-server"}}),
                  TranscriptPostOptions{true})
            .get();
    } catch (...) {
        throw CodexBootstrapError("codex_binding_persist_failed", "failed to persist Codex session binding",
                                  as_error(std::current_exception()));
    }

    const std::string auth_type = account.at("type").as_string();
    return {thread_id, session_id, auth_type,
            auth_type == "chatgpt" ? std::optional<std::string>(account.at("planType").as_string()) : std::nullopt};
}

}  // namespace lictor
