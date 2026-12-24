// Domain: codex-runtime-bridge
// src/codex-app-server-client.ts
#include "lictor/codex_app_server_client.hpp"

#include <cmath>
#include <csignal>
#include <map>
#include <regex>
#include <utility>

#include "lictor/js_json.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

constexpr int kDefaultRequestTimeoutMs = 30'000;
constexpr int kDefaultCloseTimeoutMs = 5'000;
constexpr std::size_t kMaxBufferChars = 4 * 1024 * 1024;

int positive_int(const std::optional<int>& value, int fallback) { return value && *value > 0 ? *value : fallback; }

std::exception_ptr as_error(std::exception_ptr e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception&) {
        return e;
    } catch (...) {
        return std::make_exception_ptr(std::runtime_error("unknown error"));
    }
}

std::string error_message(const std::exception_ptr& e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception& err) {
        return err.what();
    } catch (...) {
        return "unknown error";
    }
}

std::exception_ptr closed_error(const std::string& message) {
    return std::make_exception_ptr(CodexAppServerError("codex_app_server_closed", message));
}

std::string signal_name(int sig) {
    static const std::map<int, const char*> names = {
        {SIGINT, "SIGINT"}, {SIGILL, "SIGILL"}, {SIGABRT, "SIGABRT"}, {SIGFPE, "SIGFPE"}, {SIGSEGV, "SIGSEGV"},
        {SIGTERM, "SIGTERM"},
#ifndef _WIN32
        {SIGHUP, "SIGHUP"}, {SIGQUIT, "SIGQUIT"}, {SIGTRAP, "SIGTRAP"}, {SIGBUS, "SIGBUS"}, {SIGKILL, "SIGKILL"},
        {SIGUSR1, "SIGUSR1"}, {SIGUSR2, "SIGUSR2"}, {SIGPIPE, "SIGPIPE"}, {SIGALRM, "SIGALRM"},
        {SIGCHLD, "SIGCHLD"}, {SIGCONT, "SIGCONT"}, {SIGSTOP, "SIGSTOP"}, {SIGTSTP, "SIGTSTP"},
        {SIGTTIN, "SIGTTIN"}, {SIGTTOU, "SIGTTOU"}, {SIGXCPU, "SIGXCPU"}, {SIGXFSZ, "SIGXFSZ"},
        {SIGVTALRM, "SIGVTALRM"}, {SIGPROF, "SIGPROF"}, {SIGSYS, "SIGSYS"},
#endif
    };
    const auto it = names.find(sig);
    return it != names.end() ? it->second : std::to_string(sig);
}

std::string redact_diagnostic(const std::string& message) {
    static const std::regex key_re("\\b(?:sk|sess|rk)-[A-Za-z0-9_-]{8,}\\b", std::regex::ECMAScript);
    static const std::regex bearer_re("(authorization\\s*[:=]\\s*bearer\\s+)[^\\s]+",
                                      std::regex::ECMAScript | std::regex::icase);
    static const std::regex token_re("(\"?(?:accessToken|refreshToken|apiKey|token)\"?\\s*[:=]\\s*\")[^\"]+",
                                     std::regex::ECMAScript | std::regex::icase);
    std::string out = std::regex_replace(message, key_re, "****");
    out = std::regex_replace(out, bearer_re, "$1****");
    out = std::regex_replace(out, token_re, "$1****");
    return out;
}

std::optional<Json> default_server_request_handler(const CodexRpcServerRequest& request) {
    if (request.method == "item/commandExecution/requestApproval" || request.method == "item/fileChange/requestApproval")
        return Json::object({{"decision", "decline"}});
    if (request.method == "item/permissions/requestApproval")
        return Json::object({{"permissions", Json::object()}, {"scope", "turn"}});
    if (request.method == "tool/requestUserInput") return Json::object({{"answers", Json::object()}});
    if (request.method == "mcpServer/elicitation/request")
        return Json::object({{"action", "decline"}, {"content", nullptr}});
    throw CodexAppServerError("codex_app_server_request_failed", "unsupported app-server request: " + request.method);
}

bool is_int_number(const Json& v) {
    if (!v.is_number()) return false;
    const double d = v.as_number();
    return std::isfinite(d) && std::trunc(d) == d;
}

// The response id as a Map key: numbers and strings never collide.
std::string id_key(const Json& id) {
    return id.is_number() ? "n:" + js_number_to_string(id.as_number()) : "s:" + id.as_string();
}
std::string id_text(const Json& id) { return id.is_number() ? js_number_to_string(id.as_number()) : id.as_string(); }

// RpcMessageSchema.safeParse
bool valid_rpc_message(const Json& m) {
    if (!m.is_object()) return false;
    if (const Json* id = m.find("id"); id && !is_int_number(*id) && !id->is_string()) return false;
    if (const Json* method = m.find("method"); method && !method->is_string()) return false;
    if (const Json* error = m.find("error")) {
        if (!error->is_object()) return false;
        const Json* code = error->find("code");
        const Json* message = error->find("message");
        if (!code || !is_int_number(*code) || !message || !message->is_string()) return false;
    }
    return true;
}

// message.params ?? {}
Json params_or_empty(const Json& m) {
    const Json* p = m.find("params");
    return p && !p->is_null() ? *p : Json::object();
}

#ifdef _WIN32
bool has_forbidden(const std::string& s, std::string_view chars) {
    for (const char c : s)
        if (chars.find(c) != std::string_view::npos) return true;
    return false;
}
#endif

std::shared_ptr<proc::Child> spawn_codex_app_server(const SpawnCodexAppServerOptions& options) {
    std::vector<std::string> args = {"app-server", "--listen", "stdio://"};
    args.insert(args.end(), options.config_args.begin(), options.config_args.end());
    proc::SpawnOptions so;
    so.cwd = options.cwd;
    so.env = options.env;
#ifndef _WIN32
    return proc::spawn(options.binary, args, so);
#else
    using namespace std::string_view_literals;
    if (has_forbidden(options.binary, "\0\r\n&|<>^"sv)) {
        throw CodexAppServerError("codex_app_server_start_failed", "unsafe character in Codex binary path");
    }
    // Through cmd.exe, so settings may not carry metacharacters either (only model names and fixed keys come here).
    for (const auto& arg : args) {
        if (has_forbidden(arg, "\0\r\n&|<>^%!"sv)) {
            throw CodexAppServerError("codex_app_server_start_failed", "unsafe character in Codex app-server argument");
        }
    }
    std::vector<std::string> cmd_args = {"/d", "/s", "/c", options.binary};
    cmd_args.insert(cmd_args.end(), args.begin(), args.end());
    return proc::spawn(platform::getenv_utf8("ComSpec").value_or("cmd.exe"), cmd_args, so);
#endif
}

}  // namespace

struct CodexAppServerClient::State : std::enable_shared_from_this<State> {
    std::shared_ptr<proc::Child> child;
    std::int64_t next_request_id = 1;
    std::string stdout_buffer;
    bool closed = false;
    bool exited = false;
    bool stdin_ended = false;
    std::exception_ptr fatal_error;
    int request_timeout_ms = kDefaultRequestTimeoutMs;
    std::function<void(const std::string&)> on_diagnostic;
    CodexServerRequestHandler server_request_handler;
    rt::Deferred<bool> exit_promise;

    struct PendingRequest {
        std::string method;
        rt::Deferred<Json> deferred;
        rt::TimerId timer;
    };
    struct PendingNotification {
        std::string method;
        rt::Deferred<CodexRpcNotification> deferred;
        rt::TimerId timer;
    };
    std::map<std::string, PendingRequest> pending;
    std::map<std::uint64_t, PendingNotification> notification_waiters;
    std::uint64_t next_waiter_id = 1;
    std::map<std::uint64_t, std::function<void(const CodexRpcNotification&)>> notification_listeners;
    std::uint64_t next_listener_id = 1;

    std::exception_ptr unavailable() const {
        return fatal_error ? fatal_error : closed_error("codex app-server is not available");
    }

    void diagnostic(const std::string& message) {
        if (on_diagnostic) on_diagnostic(message);
    }

    void write(const Json& message) {
        if (!child || stdin_ended || child->exited()) {
            throw CodexAppServerError("codex_app_server_closed", "codex app-server stdin is not writable");
        }
        child->write_stdin(js_stringify(message) + "\n");
    }

    void kill_child() {
        if (child) child->kill();
    }

    void fail(std::exception_ptr error) {
        if (fatal_error) return;
        fatal_error = error;
        reject_all(error);
        if (!exited) kill_child();
    }

    void reject_all(const std::exception_ptr& error) {
        auto pending_now = std::move(pending);
        pending.clear();
        for (auto& [id, p] : pending_now) {
            rt::clear_timer(p.timer);
            p.deferred.reject(error);
        }
        auto waiters = std::move(notification_waiters);
        notification_waiters.clear();
        for (auto& [id, w] : waiters) {
            rt::clear_timer(w.timer);
            w.deferred.reject(error);
        }
    }

    void on_exit(std::optional<int> code, std::optional<int> signal) {
        exited = true;
        const std::exception_ptr error =
            fatal_error ? fatal_error
                        : closed_error("codex app-server exited (code=" + (code ? std::to_string(*code) : "null") +
                                       ", signal=" + (signal ? signal_name(*signal) : "null") + ")");
        reject_all(error);
        exit_promise.resolve(true);
    }

    void on_stderr(std::string_view chunk) {
        const std::string safe = js_trim_utf8(redact_diagnostic(encode_utf8(decode_utf8_lossy(chunk))));
        if (!safe.empty()) diagnostic(str::slice_units(safe, 2'000));
    }

    void on_stdout(std::string_view chunk) {
        if (fatal_error) return;
        stdout_buffer.append(chunk);
        if (stdout_buffer.size() > kMaxBufferChars &&
            str::utf16_length(encode_utf8(decode_utf8_lossy(stdout_buffer))) > kMaxBufferChars) {
            fail(std::make_exception_ptr(CodexAppServerError(
                "codex_app_server_protocol_error",
                "codex app-server JSONL buffer exceeded 4 MiB without a complete line")));
            return;
        }
        const std::size_t last_nl = stdout_buffer.rfind('\n');
        if (last_nl == std::string::npos) return;
        const std::string complete = stdout_buffer.substr(0, last_nl);
        stdout_buffer.erase(0, last_nl + 1);
        for (std::string line : str::split(complete, "\n")) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            line = encode_utf8(decode_utf8_lossy(line));
            if (js_trim_utf8(line).empty()) continue;
            handle_line(line);
            if (fatal_error) return;
        }
    }

    void handle_line(const std::string& line) {
        Json message;
        try {
            message = Json::parse(line, 512);
        } catch (...) {
            fail(std::make_exception_ptr(CodexAppServerError("codex_app_server_protocol_error",
                                                             "codex app-server emitted malformed JSONL",
                                                             as_error(std::current_exception()))));
            return;
        }
        if (!valid_rpc_message(message)) {
            fail(std::make_exception_ptr(CodexAppServerError("codex_app_server_protocol_error",
                                                             "codex app-server emitted an invalid JSON-RPC message")));
            return;
        }
        const Json* id = message.find("id");
        const Json* method = message.find("method");
        const bool has_method = method && !method->as_string().empty();

        if (id && has_method) {
            handle_server_request({*id, method->as_string(), params_or_empty(message)});
            return;
        }
        if (id) {
            const auto it = pending.find(id_key(*id));
            if (it == pending.end()) {
                fail(std::make_exception_ptr(CodexAppServerError(
                    "codex_app_server_protocol_error",
                    "codex app-server returned unknown or duplicate response id=" + id_text(*id))));
                return;
            }
            PendingRequest p = std::move(it->second);
            pending.erase(it);
            rt::clear_timer(p.timer);
            if (const Json* error = message.find("error")) {
                p.deferred.reject(std::make_exception_ptr(CodexAppServerError(
                    "codex_app_server_request_failed",
                    p.method + " failed (" + js_number_to_string(error->at("code").as_number()) +
                        "): " + error->at("message").as_string())));
            } else if (const Json* result = message.find("result")) {
                p.deferred.resolve(*result);
            } else {
                p.deferred.reject(std::make_exception_ptr(CodexAppServerError(
                    "codex_app_server_protocol_error", p.method + " response omitted result and error")));
            }
            return;
        }
        if (has_method) {
            const CodexRpcNotification notification{method->as_string(), params_or_empty(message)};
            std::vector<std::uint64_t> matched;
            for (const auto& [wid, w] : notification_waiters)
                if (w.method == notification.method) matched.push_back(wid);
            for (const auto wid : matched) {
                auto it = notification_waiters.find(wid);
                if (it == notification_waiters.end()) continue;
                PendingNotification w = std::move(it->second);
                notification_waiters.erase(it);
                rt::clear_timer(w.timer);
                w.deferred.resolve(notification);
            }
            const auto listeners = notification_listeners;  // [...this.notificationListeners]
            for (const auto& [lid, listener] : listeners) listener(notification);
            return;
        }
        fail(std::make_exception_ptr(CodexAppServerError("codex_app_server_protocol_error",
                                                         "codex app-server emitted an unclassifiable JSON-RPC message")));
    }

    // `void this.handleServerRequest(...)`: answered without blocking the reader.
    void handle_server_request(CodexRpcServerRequest request) {
        auto self = shared_from_this();
        rt::spawn([self, request = std::move(request)] {
            try {
                const std::optional<Json> result = self->server_request_handler(request);
                Json answer = Json::object({{"id", request.id}});
                if (result) answer.set("result", *result);
                self->write(answer);
            } catch (...) {
                const std::string safe = str::slice_units(error_message(as_error(std::current_exception())), 500);
                try {
                    self->write(Json::object(
                        {{"id", request.id},
                         {"error", Json::object({{"code", -32603},
                                                 {"message", safe.empty() ? std::string("server request rejected")
                                                                          : safe}})}}));
                } catch (...) {
                    self->diagnostic("failed to answer Codex server request: " +
                                     redact_diagnostic(error_message(std::current_exception())));
                }
            }
        });
    }
};

CodexAppServerClient::CodexAppServerClient(std::shared_ptr<proc::Child> child, const CodexAppServerClientOptions& options,
                                           std::exception_ptr start_error)
    : s_(std::make_shared<State>()) {
    rt::JsScope js;
    s_->child = std::move(child);
    s_->request_timeout_ms = positive_int(options.request_timeout_ms, kDefaultRequestTimeoutMs);
    s_->on_diagnostic = options.on_diagnostic;
    s_->server_request_handler =
        options.server_request_handler ? options.server_request_handler : default_server_request_handler;

    if (!s_->child) {
        // child.once("error"): the process never started, and no "exit" follows.
        s_->fail(std::make_exception_ptr(CodexAppServerError("codex_app_server_start_failed",
                                                             "codex app-server process failed", start_error)));
        s_->exited = true;
        s_->exit_promise.resolve(true);
        return;
    }
    std::weak_ptr<State> weak = s_;
    s_->child->on_stdout = [weak](std::string_view chunk) {
        if (auto s = weak.lock()) s->on_stdout(chunk);
    };
    s_->child->on_stderr = [weak](std::string_view chunk) {
        if (auto s = weak.lock()) s->on_stderr(chunk);
    };
    s_->child->on_exit = [weak](std::optional<int> code, std::optional<int> signal) {
        if (auto s = weak.lock()) s->on_exit(code, signal);
    };
    s_->child->start();
}

CodexAppServerClient::~CodexAppServerClient() = default;

std::shared_ptr<CodexAppServerClient> CodexAppServerClient::spawn(const SpawnCodexAppServerOptions& options) {
    std::shared_ptr<proc::Child> child;
    std::exception_ptr start_error;
    if (options.spawn_process) {
        child = options.spawn_process();
    } else {
        try {
            child = spawn_codex_app_server(options);
        } catch (const CodexAppServerError&) {
            throw;  // unsafe argument: thrown synchronously, as in the TS
        } catch (...) {
            start_error = as_error(std::current_exception());
        }
    }
    return std::make_shared<CodexAppServerClient>(child, options, start_error);
}

rt::Deferred<Json> CodexAppServerClient::request_async(const std::string& method, const Json& params) {
    rt::JsScope js;
    rt::Deferred<Json> deferred;
    if (s_->closed || s_->exited || s_->fatal_error) {
        deferred.reject(s_->unavailable());
        return deferred;
    }
    const std::int64_t id = s_->next_request_id++;
    const std::string key = id_key(Json(id));
    std::weak_ptr<State> weak = s_;
    const rt::TimerId timer = rt::set_timeout(s_->request_timeout_ms, [weak, key, method, deferred] {
        if (auto s = weak.lock()) s->pending.erase(key);
        deferred.reject(std::make_exception_ptr(
            CodexAppServerError("codex_app_server_timeout", "codex app-server request timed out: " + method)));
    });
    s_->pending.emplace(key, State::PendingRequest{method, deferred, timer});
    try {
        s_->write(Json::object({{"id", id}, {"method", method}, {"params", params}}));
    } catch (...) {
        rt::clear_timer(timer);
        s_->pending.erase(key);
        deferred.reject(as_error(std::current_exception()));
    }
    return deferred;
}

Json CodexAppServerClient::request(const std::string& method, const Json& params) {
    return request_async(method, params).get();
}

void CodexAppServerClient::notify(const std::string& method, const Json& params) {
    rt::JsScope js;
    if (s_->closed || s_->exited || s_->fatal_error) std::rethrow_exception(s_->unavailable());
    s_->write(Json::object({{"method", method}, {"params", params}}));
}

std::function<void()> CodexAppServerClient::on_notification(std::function<void(const CodexRpcNotification&)> listener) {
    rt::JsScope js;
    const std::uint64_t id = s_->next_listener_id++;
    s_->notification_listeners.emplace(id, std::move(listener));
    std::weak_ptr<State> weak = s_;
    return [weak, id] {
        rt::JsScope js;
        if (auto s = weak.lock()) s->notification_listeners.erase(id);
    };
}

rt::Deferred<CodexRpcNotification> CodexAppServerClient::wait_for_notification(const std::string& method,
                                                                              std::optional<int> timeout_ms) {
    rt::JsScope js;
    rt::Deferred<CodexRpcNotification> deferred;
    if (s_->closed || s_->exited || s_->fatal_error) {
        deferred.reject(s_->unavailable());
        return deferred;
    }
    const std::uint64_t wid = s_->next_waiter_id++;
    std::weak_ptr<State> weak = s_;
    const int ms = positive_int(timeout_ms ? timeout_ms : std::optional<int>(s_->request_timeout_ms), s_->request_timeout_ms);
    const rt::TimerId timer = rt::set_timeout(ms, [weak, wid, method, deferred] {
        if (auto s = weak.lock()) s->notification_waiters.erase(wid);
        deferred.reject(std::make_exception_ptr(
            CodexAppServerError("codex_app_server_timeout", "codex app-server notification timed out: " + method)));
    });
    s_->notification_waiters.emplace(wid, State::PendingNotification{method, deferred, timer});
    return deferred;
}

void CodexAppServerClient::close(std::optional<int> timeout_ms) {
    rt::JsScope js;
    if (s_->closed) return;
    s_->closed = true;
    s_->reject_all(closed_error("codex app-server client closed"));
    if (!s_->exited && s_->child) {
        s_->stdin_ended = true;
        s_->child->close_stdin();
    }
    const bool exited = s_->exit_promise.get_for(positive_int(timeout_ms, kDefaultCloseTimeoutMs)).has_value();
    if (!exited && !s_->exited) {
        s_->kill_child();
        s_->exit_promise.get();
    }
}

void CodexAppServerClient::terminate() {
    rt::JsScope js;
    if (s_->closed && s_->exited) return;
    s_->closed = true;
    s_->reject_all(closed_error("codex app-server terminated"));
    if (!s_->exited) s_->kill_child();
}

}  // namespace lictor
