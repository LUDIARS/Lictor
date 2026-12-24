// Domain: codex-runtime-bridge
// src/codex-app-server-session.ts
#include "lictor/codex_app_server_session.hpp"

#include <algorithm>

#include "lictor/codex_event_frames.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {

constexpr int kDefaultTurnTimeoutMs = 4 * 60 * 60 * 1'000;
constexpr std::size_t kMaxDeferredCompletions = 16;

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

std::shared_ptr<TranscriptFrameSink> create_ordered_sink(const StartCodexAppServerSessionOptions& options) {
    if (!options.concordia_base_url || options.concordia_base_url->empty() || !options.lictor_session_id ||
        options.lictor_session_id->empty()) {
        throw std::runtime_error("concordiaBaseUrl and lictorSessionId are required without an injected sink");
    }
    OrderedTranscriptSinkOptions o;
    o.base_url = *options.concordia_base_url;
    o.session_id = *options.lictor_session_id;
    o.get_headers = options.concordia_headers;
    o.timeout_ms = options.transcript_timeout_ms;
    o.max_attempts = options.transcript_max_attempts;
    o.retry_base_ms = options.transcript_retry_base_ms;
    o.max_queue = options.transcript_max_queue;
    return std::make_shared<OrderedTranscriptSink>(std::move(o));
}

// TurnStartResponseSchema: { turn: { id: string(min 1), status: string } }
bool valid_turn_start_response(const Json& r) {
    if (!r.is_object()) return false;
    const Json* turn = r.find("turn");
    if (!turn || !turn->is_object()) return false;
    const Json* id = turn->find("id");
    const Json* status = turn->find("status");
    return id && id->is_string() && !id->as_string().empty() && status && status->is_string();
}

struct TurnState {
    explicit TurnState(std::string thread_id) : mapper(std::move(thread_id)) {}
    CodexEventFrameMapper mapper;
    std::optional<std::string> active_turn_id;
    struct Deferred {
        CodexTurnCompletion completion;
        std::optional<CodexMappedFrame> frame;
    };
    std::vector<Deferred> deferred_completions;
    bool deferred_completions_overflowed = false;
    bool settled = false;
    rt::Deferred<bool> completion;
};

// A resolved Promise<null> stands in for "no frame to post".
std::optional<rt::Deferred<TranscriptPostResult>> post_frame(TranscriptFrameSink& sink,
                                                             const std::optional<CodexMappedFrame>& frame) {
    if (!frame) return std::nullopt;
    return sink.post(frame->kind, frame->payload);
}

void settle_completion(const std::shared_ptr<TurnState>& st, const std::shared_ptr<TranscriptFrameSink>& sink,
                       CodexTurnCompletion completion, std::optional<rt::Deferred<TranscriptPostResult>> frame_post) {
    rt::spawn([st, sink, completion = std::move(completion), frame_post] {
        try {
            if (frame_post) frame_post->get();
            sink->flush();
            if (st->settled) return;
            st->settled = true;
            if (completion.status == "completed") {
                st->completion.resolve(true);
                return;
            }
            st->completion.reject(std::make_exception_ptr(CodexDelegationError(
                "codex_turn_failed", "Codex delegation ended with status=" + completion.status +
                                         (completion.error_message && !completion.error_message->empty()
                                              ? ": " + *completion.error_message
                                              : std::string()))));
        } catch (...) {
            if (st->settled) return;
            st->settled = true;
            st->completion.reject(as_error(std::current_exception()));
        }
    });
}

}  // namespace

CodexAppServerSession start_codex_app_server_session(const StartCodexAppServerSessionOptions& options) {
    const std::shared_ptr<TranscriptFrameSink> sink = options.sink ? options.sink : create_ordered_sink(options);
    SpawnCodexAppServerOptions spawn_options;
    spawn_options.binary = options.binary;
    spawn_options.cwd = options.cwd;
    spawn_options.env = options.env;
    spawn_options.request_timeout_ms = options.request_timeout_ms;
    spawn_options.on_diagnostic = options.on_diagnostic;
    spawn_options.spawn_process = options.spawn_process;
    spawn_options.config_args = options.config_args;
    const auto client = CodexAppServerClient::spawn(spawn_options);
    const std::optional<std::string> sandbox = options.sandbox;
    try {
        BootstrapCodexSessionOptions bootstrap;
        bootstrap.cwd = options.cwd;
        bootstrap.client_version = options.lictor_version;
        bootstrap.approval_policy = "never";
        bootstrap.sandbox = sandbox.value_or("workspace-write");
        CodexSessionIdentity identity = bootstrap_codex_session(*client, *sink, bootstrap);
        return {client, sink, std::move(identity), sandbox};
    } catch (...) {
        const std::exception_ptr error = std::current_exception();
        try {
            client->close();
        } catch (...) {
        }
        std::rethrow_exception(error);
    }
}

void run_codex_delegation_turn(const CodexAppServerSession& session, const RunCodexDelegationOptions& options) {
    // A completion that arrives while turn/start is still unanswered cannot be
    // attributed: this turn's id is not known yet. Taking it would let the
    // `turn_aborted` of the previous, interrupted turn end this delegation
    // before the model ran (Memoria #1355: turn_aborted(interrupted) 332 ms in).
    // Hold such completions until the id is known, then match them.
    auto st = std::make_shared<TurnState>(session.identity.thread_id);
    const std::shared_ptr<TranscriptFrameSink> sink = session.sink;
    const std::string thread_id = session.identity.thread_id;

    const auto handle_notification = [st, sink, thread_id](const CodexRpcNotification& notification) {
        if (st->settled) return;
        const auto observed_thread_id = notification_thread_id(notification);
        if (observed_thread_id && !observed_thread_id->empty() && *observed_thread_id != thread_id) {
            st->settled = true;
            st->completion.reject(std::make_exception_ptr(CodexDelegationError(
                "codex_thread_mismatch", "received " + notification.method + " for an unexpected Codex thread")));
            return;
        }

        const auto completion = parse_turn_completion(notification, thread_id);
        // This turn's id is unknown, so whose completion this is cannot be told yet: hold it.
        if (completion && !st->active_turn_id) {
            if (st->deferred_completions.size() >= kMaxDeferredCompletions) {
                st->deferred_completions.clear();
                st->deferred_completions_overflowed = true;
                return;
            }
            if (!st->deferred_completions_overflowed) {
                st->deferred_completions.push_back({*completion, st->mapper.map(notification)});
            }
            return;
        }
        // Another turn's completion is not our result: it is the cleanup of the
        // interrupted previous turn, so keep waiting for ours.
        if (completion && completion->turn_id != *st->active_turn_id) return;

        const auto frame = st->mapper.map(notification);
        const auto frame_post = post_frame(*sink, frame);
        if (completion) {
            settle_completion(st, sink, *completion, frame_post);
            return;
        }
        if (frame_post) {
            rt::spawn([st, frame_post] {
                try {
                    frame_post->get();
                } catch (...) {
                    if (st->settled) return;
                    st->settled = true;
                    st->completion.reject(as_error(std::current_exception()));
                }
            });
        }
    };

    const auto unsubscribe = session.client->on_notification(handle_notification);
    const auto finally = [&] {
        st->settled = true;
        unsubscribe();
    };

    try {
        Json turn_raw;
        try {
            turn_raw = session.client->request(
                "turn/start",
                Json::object({
                    {"threadId", thread_id},
                    {"input", Json::array({Json::object({{"type", "text"}, {"text", options.prompt}})})},
                    {"cwd", options.cwd},
                    {"approvalPolicy", "never"},
                    {"sandboxPolicy", turn_sandbox_policy(session.sandbox, options.cwd)},
                }));
        } catch (...) {
            throw CodexDelegationError("codex_turn_start_failed", "Codex delegation turn/start failed",
                                       as_error(std::current_exception()));
        }
        if (!valid_turn_start_response(turn_raw)) {
            throw CodexDelegationError("codex_turn_start_failed", "Codex turn/start response omitted the turn id");
        }
        st->active_turn_id = turn_raw.at("turn").at("id").as_string();
        if (st->deferred_completions_overflowed) {
            throw CodexDelegationError("codex_turn_start_failed",
                                       "Codex emitted too many turn completions before the turn/start response");
        }
        // The id is known: adopt only this turn's held completion, drop the others.
        const auto it = std::find_if(st->deferred_completions.begin(), st->deferred_completions.end(),
                                     [&](const TurnState::Deferred& d) { return d.completion.turn_id == *st->active_turn_id; });
        std::optional<TurnState::Deferred> deferred_completion;
        if (it != st->deferred_completions.end()) deferred_completion = *it;
        st->deferred_completions.clear();
        if (deferred_completion) {
            settle_completion(st, sink, deferred_completion->completion, post_frame(*sink, deferred_completion->frame));
        }

        const int timeout = positive_int(options.turn_timeout_ms, kDefaultTurnTimeoutMs);
        if (!st->completion.get_for(timeout)) {
            throw CodexDelegationError("codex_turn_timeout", "Codex delegation turn timed out");
        }
    } catch (...) {
        finally();
        throw;
    }
    finally();
}

void close_codex_app_server_session(const CodexAppServerSession& session) {
    std::exception_ptr flush_error;
    try {
        session.sink->flush();
    } catch (...) {
        flush_error = as_error(std::current_exception());
    }
    session.client->close();
    if (flush_error) std::rethrow_exception(flush_error);
}

// turn/start sandboxPolicy. Unset keeps workspace-write (writes only under cwd,
// no network). A danger-full-access delegation from Cc runs unconfined (like
// Satelles' host access).
Json turn_sandbox_policy(const std::optional<CodexSandboxMode>& sandbox, const std::string& cwd) {
    if (sandbox == "danger-full-access") return Json::object({{"type", "dangerFullAccess"}});
    if (sandbox == "read-only") return Json::object({{"type", "readOnly"}});
    return Json::object(
        {{"type", "workspaceWrite"}, {"writableRoots", Json::array({Json(cwd)})}, {"networkAccess", false}});
}

}  // namespace lictor
