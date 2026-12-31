// Domain: session-coordination
// src/wrap.ts — see lictor/wrap.hpp.
#include "lictor/wrap.hpp"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "lictor/active_repos.hpp"
#include "lictor/agy_pty.hpp"
#include "lictor/answer_code.hpp"
#include "lictor/ask_marker.hpp"
#include "lictor/ask_marker_activation.hpp"
#include "lictor/ask_question_relay.hpp"
#include "lictor/claude_session_launch.hpp"
#include "lictor/codex_app_server_client.hpp"
#include "lictor/codex_app_server_session.hpp"
#include "lictor/codex_config_file.hpp"
#include "lictor/codex_launch_policy.hpp"
#include "lictor/codex_resume_binding.hpp"
#include "lictor/collaboration_transport.hpp"
#include "lictor/concordia.hpp"
#include "lictor/concordia_session.hpp"
#include "lictor/delegation_inject.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/exit_deadline.hpp"
#include "lictor/graceful_exit.hpp"
#include "lictor/grok_transcript_pin.hpp"
#include "lictor/harness_hook.hpp"
#include "lictor/initial_prompt.hpp"
#include "lictor/initial_prompt_echo.hpp"
#include "lictor/inject_origin.hpp"
#include "lictor/inject_report.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/launch_stages.hpp"
#include "lictor/lictor_command.hpp"
#include "lictor/live_state.hpp"
#include "lictor/meta.hpp"
#include "lictor/osc.hpp"
#include "lictor/pending_question_gate.hpp"
#include "lictor/pending_stat_instructions.hpp"
#include "lictor/pending_tasks.hpp"
#include "lictor/platform.hpp"
#include "lictor/process_tree.hpp"
#include "lictor/provider_runtime_metadata.hpp"
#include "lictor/pty.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_archive.hpp"
#include "lictor/session_collaboration.hpp"
#include "lictor/session_end_skill.hpp"
#include "lictor/session_identity_env.hpp"
#include "lictor/session_secret.hpp"
#include "lictor/session_shutdown.hpp"
#include "lictor/session_store.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/signals.hpp"
#include "lictor/skill_injector.hpp"
#include "lictor/startup_inject_gate.hpp"
#include "lictor/stat.hpp"
#include "lictor/startup_inject_gate.hpp"
#include "lictor/submit_watchdog.hpp"
#include "lictor/task_inquiry.hpp"
#include "lictor/task_relay.hpp"
#include "lictor/text.hpp"
#include "lictor/transcript_sink.hpp"
#include "lictor/transcript_tail.hpp"
#include "lictor/user_activity.hpp"
#include "lictor/version.hpp"
#include "lictor/workspace_trust_seed.hpp"

namespace lictor {
namespace {

void err(const std::string& s) { std::fputs(s.c_str(), stderr); std::fflush(stderr); }
void log_line(const std::string& m) { err("lictor: " + m + "\n"); }

std::optional<std::string> env_get(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    if (it == env.end()) return std::nullopt;
    return it->second;
}

// envInt: positive finite number, else fallback.
int env_int(const std::optional<std::string>& raw, int fallback) {
    if (!raw) return fallback;
    const auto t = str::trim(*raw);
    if (t.empty()) return fallback;
    char* end = nullptr;
    const double n = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || *end != '\0') return fallback;
    if (!(n > 0) || n > 2147483647.0) return fallback;
    return static_cast<int>(n);
}

std::string error_message(std::exception_ptr e) {
    try {
        if (e) std::rethrow_exception(e);
    } catch (const std::exception& ex) {
        return ex.what();
    } catch (...) {
    }
    return "unknown error";
}

bool is_windows() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

void terminate_pty(const std::shared_ptr<pty::Pty>& child, const std::string& signal) {
    if (!child) return;
    if (is_windows()) {
        child->kill();
        return;
    }
    child->kill(signal);
}

std::string signal_number_to_name(int signal) {
    switch (signal) {
        case 1: return "SIGHUP";
        case 2: return "SIGINT";
        case 9: return "SIGKILL";
        case 15: return "SIGTERM";
        default: return "SIGTERM";
    }
}

[[noreturn]] void reraise_signal(int signal) {
#ifndef _WIN32
    const std::string name = signal_number_to_name(signal);
    const int sig = name == "SIGHUP" ? SIGHUP : name == "SIGINT" ? SIGINT : name == "SIGKILL" ? SIGKILL : SIGTERM;
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    rt::exit_process(128 + sig);
#else
    rt::exit_process(128 + signal);
#endif
}

class VolatileTranscriptSink : public TranscriptFrameSink {
public:
    rt::Deferred<TranscriptPostResult> post(const std::string&, const Json&, const TranscriptPostOptions&) override {
        rt::Deferred<TranscriptPostResult> d;
        d.resolve(TranscriptPostResult{seq_++, true});
        return d;
    }
    void flush() override {}

private:
    std::int64_t seq_ = 0;
};

// seedSkills: persona / session-context / session-end skills, best-effort.
void seed_skills(SkillInjector& injector, const Meta& meta) {
    if (meta.persona && meta.persona->is_object()) {
        const Json& persona = *meta.persona;
        const Json* tpl = persona.find("skill_template");
        if (tpl && tpl->is_string()) {
            const Json* dn = persona.find("display_name");
            const Json* nm = persona.find("name");
            const std::string display = dn && dn->is_string() ? dn->as_string() : "";
            const std::string role = nm && nm->is_string() ? nm->as_string() : "persona";
            const std::string description =
                !display.empty() ? "Concordia-assigned persona for this session (" + role + " / " + display + ")"
                                 : "Concordia-assigned persona for this session (" + role + ")";
            try {
                injector.write_skill("lictor-persona",
                                     render_skill_md({"lictor-persona", description, tpl->as_string()}));
            } catch (const std::exception& e) {
                err(std::string("lictor: skill seed (persona) failed: ") + e.what() + "\n");
            }
        }
    }
    sync_session_context_skill(injector, meta.cwd);
    try {
        injector.write_skill(kSessionEndSkillName,
                             render_skill_md({kSessionEndSkillName, kSessionEndSkillDescription, kSessionEndSkillBody}));
    } catch (const std::exception& e) {
        err(std::string("lictor: skill seed (session-end) failed: ") + e.what() + "\n");
    }
}

// Strip OSC / CSI / C0 and collapse whitespace (the regex chain in
// detachedWorkspaceTrustPrompt).
std::string plain_trust_text(const std::string& output) {
    std::string a;
    a.reserve(output.size());
    for (std::size_t i = 0; i < output.size();) {
        if (output[i] == '\x1b' && i + 1 < output.size() && output[i + 1] == ']') {
            // /\x1b\][^\x07]*(?:\x07|\x1b\\)/ — greedy: the first BEL ends it;
            // without a BEL, the last ESC\ does; otherwise no match.
            const auto bel = output.find('\x07', i + 2);
            if (bel != std::string::npos) {
                i = bel + 1;
                continue;
            }
            const auto st = output.rfind("\x1b\\");
            if (st != std::string::npos && st >= i + 2) {
                i = st + 2;
                continue;
            }
        }
        a.push_back(output[i]);
        ++i;
    }
    std::string b;
    b.reserve(a.size());
    for (std::size_t i = 0; i < a.size();) {
        if (a[i] == '\x1b' && i + 1 < a.size() && a[i + 1] == '[') {
            std::size_t j = i + 2;
            while (j < a.size() && a[j] >= 0x30 && a[j] <= 0x3f) ++j;
            while (j < a.size() && a[j] >= 0x20 && a[j] <= 0x2f) ++j;
            if (j < a.size() && a[j] >= 0x40 && a[j] <= 0x7e) {
                b.push_back(' ');
                i = j + 1;
                continue;
            }
        }
        b.push_back(a[i]);
        ++i;
    }
    // C0/DEL runs and whitespace runs collapse to one space.
    std::string c;
    c.reserve(b.size());
    bool in_space = false;
    for (std::size_t i = 0; i < b.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(b[i]);
        bool space = ch < 0x20 || ch == 0x7f || ch == ' ';
        // U+00A0 (C2 A0) and U+3000 (E3 80 80) are \s too.
        std::size_t extra = 0;
        if (ch == 0xC2 && i + 1 < b.size() && static_cast<unsigned char>(b[i + 1]) == 0xA0) {
            space = true;
            extra = 1;
        } else if (ch == 0xE3 && i + 2 < b.size() && static_cast<unsigned char>(b[i + 1]) == 0x80 &&
                   static_cast<unsigned char>(b[i + 2]) == 0x80) {
            space = true;
            extra = 2;
        }
        if (space) {
            if (!in_space) c.push_back(' ');
            in_space = true;
            i += extra;
        } else {
            c.push_back(b[i]);
            in_space = false;
        }
    }
    return c;
}

}  // namespace

CodexTransport codex_transport(const proc::Env& env) {
    auto raw = env_get(env, "LICTOR_CODEX_TRANSPORT");
    std::string v = raw ? str::trim(*raw) : "";
    if (v.empty()) v = "app-server";
    if (v == "app-server") return CodexTransport::AppServer;
    if (v == "legacy") return CodexTransport::Legacy;
    throw std::runtime_error("invalid LICTOR_CODEX_TRANSPORT=" + v + "; expected app-server or legacy");
}

CodexTransport resolve_codex_transport(const proc::Env& env, bool has_delegation_prompt) {
    const auto configured = codex_transport(env);
    if (configured != CodexTransport::AppServer) return configured;
    const auto raw = env_get(env, "LICTOR_CODEX_TRANSPORT");
    if (raw && !str::trim(*raw).empty()) return configured;
    return has_delegation_prompt ? CodexTransport::AppServer : CodexTransport::Legacy;
}

std::string codex_originator_marker(const std::optional<std::string>& session_id) {
    return session_id && !session_id->empty() ? "lictor:" + *session_id : "lictor";
}

std::string normalize_pty_term(const std::optional<std::string>& raw) {
    const std::string value = raw ? str::trim(*raw) : "";
    std::string lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (value.empty() || lower == "dumb" || lower == "unknown") return "xterm-256color";
    return value;
}

std::optional<std::vector<std::string>> detached_workspace_trust_prompt(const std::string& provider_name,
                                                                        const std::string& output) {
    const std::string plain = plain_trust_text(output);
    const auto has = [&](const std::string& s) { return plain.find(s) != std::string::npos; };
    const auto index_of = [&](const std::string& s) -> long long {
        const auto p = plain.find(s);
        return p == std::string::npos ? -1 : static_cast<long long>(p);
    };
    const auto keys_for = [&](const std::string& yes, const std::string& no) -> std::vector<std::string> {
        const long long yes_index = index_of(yes);
        const long long no_index = index_of(no);
        if (has("\xE2\x9D\xAF " + yes)) return {"\r"};
        const bool no_selected = has("\xE2\x9D\xAF " + no) || no_index < yes_index;
        if (!no_selected) return {"\r"};
        return {no_index < yes_index ? "\x1b[B" : "\x1b[A", "\r"};
    };
    if (provider_name == "codex") {
        const bool matched = has("Do you trust the contents of this directory?") && has("Yes, continue") && has("No, quit");
        if (matched) return keys_for("Yes, continue", "No, quit");
        return std::nullopt;
    }
    if (provider_name == "claude") {
        const bool matched = has("Quick safety check:") && has("Yes, I trust this folder") && has("No, exit");
        if (matched) return keys_for("Yes, I trust this folder", "No, exit");
        return std::nullopt;
    }
    return std::nullopt;
}

proc::Env strip_child_session_env(const proc::Env& env, const ProviderConfig& provider) {
    proc::Env out = env;
    if (provider.name != "claude") return out;
    for (const char* key : kChildSessionEnvKeys) out.erase(key);
    return out;
}

namespace {

constexpr const char* kLaunchPromptSource = "launch-prompt";
// Shorter than what is left of the exit deadline.
constexpr int kStageFlushMs = 5'000;

// Mutable session state shared by the callbacks (all touched under the js lock).
struct WrapState {
    bool saw_session_turn = false;
    std::set<long long> marker_question_ids;
    std::set<long long> locally_answered_marker_question_ids;
    std::map<long long, AnswerQuestionBody> unconfirmed_local_answers;  // sent, but the registry did not say whether it took them
    HandledEvents handled;
    std::vector<std::pair<long long, AskMarker>> open_marker_questions;  // Map (insertion order)
    std::set<long long> picker_question_ids;
    std::function<bool()> startup_boot_check = [] { return true; };
    std::shared_ptr<AgyLaunch> agy_launch;
    bool shared_cleanup_done = false;
    std::optional<rt::TimerId> stat_timer;
    std::optional<rt::TimerId> poll_timer;
    std::shared_ptr<pty::Pty> child;
    bool child_exited = false;
    bool shutdown_requested = false;
    std::optional<GracefulExitHandle> graceful_exit;
    std::optional<TranscriptTailHandle> transcript_tail;
    std::optional<DelegationInjector> delegation_injector;
    std::shared_ptr<TranscriptFrameSink> codex_transcript_sink;
    std::optional<CodexAppServerSession> codex_app_server_session;
    bool workspace_trust_pending = false;
    std::string workspace_trust_output;
    bool stdin_tty = false;
    bool stdin_was_raw = false;
    std::optional<console::ListenerId> resize_id;
    bool session_resources_cleaned = false;
    std::shared_ptr<LaunchStages> stages;  // only when a registry launched this session
    bool stop_asked = false;
    bool prompt_unreadable = false;
    std::optional<std::string> archived = std::string();  // LaunchStages::closed
};

void erase_open_marker(WrapState& s, long long qid) {
    auto& v = s.open_marker_questions;
    v.erase(std::remove_if(v.begin(), v.end(), [qid](const auto& e) { return e.first == qid; }), v.end());
}

// Ends the session the way /v1/shutdown does. Before the terminal is up it only leaves a note.
void end_session(const std::shared_ptr<SidecarContext>& ctx, const std::shared_ptr<WrapState>& s, const std::string& reason) {
    s->stop_asked = true;
    if (!ctx->shutdown) return;
    rt::spawn([shutdown = ctx->shutdown, reason] {
        ShutdownRequest request;
        request.reason = reason;
        (void)shutdown->run(request);
    });
}

}  // namespace

void run_wrapped(std::span<const std::string> args, const ProviderConfig& provider_in) {
    const auto provider_ptr = std::make_shared<const ProviderConfig>(provider_in);
    const ProviderConfig& provider = *provider_ptr;
    const auto S = std::make_shared<WrapState>();
    // Before anything reads the environment or starts a child: no wrapped AI may inherit the stamp.
    ConcordiaRegistrationExtras registration;
    registration.owner_stamp = take_owner_stamp_from_process();
    registration.starts_cli = true;
    const proc::Env process_env = proc::current_env();

    console::enable_vt_output();

    Meta base_meta = gather_base_meta();
    base_meta.provider = provider.name;
    const auto runtime_metadata = provider_runtime_metadata(provider.name, args);

    // Concordia registration — best-effort.
    const auto concordia = try_register_concordia(base_meta, provider, runtime_metadata, registration);
    if (concordia) {
        base_meta.session_id = concordia->id;
        base_meta.persona = concordia->persona;
        base_meta.role_label = concordia->role_label;
    }

    std::string session_id_for_skills = concordia ? concordia->id : "lictor-" + str::uuid();
    for (auto& ch : session_id_for_skills) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (!ok) ch = '-';
    }
    std::optional<SessionStore> session_store;
    if (provider.supports_skills) {
        OpenSessionStoreInput in;
        in.env = process_env;
        in.cwd = base_meta.cwd;
        in.home = platform::home_dir();
        in.session_id = session_id_for_skills;
        in.strategy = provider.skill_strategy;
        session_store = open_session_store(in);
    }
    const std::shared_ptr<SkillInjector> injector = session_store ? session_store->injector : nullptr;
    if (injector) {
        seed_skills(*injector, base_meta);
        seed_task_protocol_skill(*injector);
    }

    const auto pending_stat_instructions = std::make_shared<PendingStatInstructions>();
    const auto ctx = std::make_shared<SidecarContext>();
    ctx->meta = std::move(base_meta);
    Meta& meta = ctx->meta;
    ctx->concordia = concordia ? concordia->client : nullptr;
    ctx->session_id = concordia ? std::optional<std::string>(concordia->id) : std::nullopt;
    ctx->role_label = meta.role_label;
    ctx->injector = injector;
    ctx->pending_stat_instructions = pending_stat_instructions;
    ctx->notify_state = new_notify_state();
    ctx->task_state = new_task_state();
    ctx->ask_user_question_disabled = false;

    const auto sidecar = start_sidecar(ctx);

    if (concordia && concordia->enrollment && !concordia->client->cfg.registry_url.empty()) {
        LaunchStagesOptions lo;
        lo.send = [client = concordia->client, id = concordia->id](const Json& body) { client->report_launch_stage(id, body); };
        lo.has_prompt = initial_prompt_source_path(process_env).has_value();
        lo.until_result = lo.has_prompt && env_get(process_env, kLaunchUntilEnv) == "result";
        lo.on_work_ended = [ctx, weak = std::weak_ptr<WrapState>(S)] {
            if (const auto s = weak.lock()) end_session(ctx, s, "launch-finished");
        };
        lo.log = log_line;
        S->stages = LaunchStages::create(std::move(lo));
        S->stages->sidecar_open(sidecar->port);
    }

    if (concordia) {
        const auto client = concordia->client;
        const std::string id = concordia->id;
        const int port = sidecar->port;
        rt::spawn([client, id, port] {
            try {
                SessionPatch patch;
                Json md = Json::object();
                md.set("lictor_port", Json(static_cast<double>(port)));
                patch.metadata = md;
                client->patch_session(id, patch);
            } catch (const std::exception& e) {
                err(std::string("lictor: failed to publish lictor_port to Concordia (") + e.what() + ")\n");
            }
        });
        rt::spawn([ctx, client, id] {
            try {
                poll_discord_channels(*ctx, *client, id);
            } catch (...) {
            }
        });
    }

    apply_auto_title(*ctx, gather_repo_stat(meta.cwd));

    const auto report_inject_problem = create_inject_reporter(
        [ctx]() -> std::optional<InjectReportTarget> {
            if (!ctx->concordia || !ctx->session_id) return std::nullopt;
            const auto client = ctx->concordia;
            return InjectReportTarget{
                [client](const std::string& id, const ConcordiaEventPayload& p) { client->event(id, p); },
                *ctx->session_id};
        },
        provider.name);
    const auto report_inject_drop = [report_inject_problem](const InjectDrop& drop) {
        report_inject_problem(kInjectDroppedKind, inject_drop_payload(drop));
    };
    if (session_store && session_store->problem) {
        err("lictor: session dir unavailable to claude (reason=" + *session_store->problem + ")\n");
        Json p = Json::object();
        p.set("reason", Json(*session_store->problem));
        report_inject_problem(kSessionDirUnavailableKind, p);
    }

    SubmitWatchdogOptions wd_opts;
    wd_opts.write = [ctx, S](std::string_view d) {
        if (S->stages) S->stages->prompt_retried();
        if (ctx->pty_writer) ctx->pty_writer(std::string(d));
    };
    wd_opts.paused = [ctx] { return ctx->permission_hold && ctx->permission_hold->is_open(); };
    wd_opts.timeout_ms = env_int(env_get(process_env, "LICTOR_SUBMIT_WATCHDOG_MS"), 2000);
    wd_opts.max_retries =
        env_int(env_get(process_env, "LICTOR_SUBMIT_WATCHDOG_MAX_RETRIES"), kDefaultSubmitWatchdogMaxRetries);
    wd_opts.on_give_up = [report_inject_problem, S](const SubmitWatchdogGiveUp& info) {
        if (S->stages && info.source == kLaunchPromptSource) S->stages->prompt_refused();
        Json p = Json::object();
        p.set("source", json_opt_string(info.source));
        p.set("chars", info.chars ? Json(*info.chars) : Json());
        p.set("forced_enter_count", Json(static_cast<double>(info.retries)));
        p.set("waited_ms", Json(static_cast<double>(info.waited_ms)));
        report_inject_problem("lictor.inject.unsubmitted", p);
    };
    wd_opts.log = log_line;
    const auto submit_watchdog = std::make_shared<SubmitWatchdog>(create_submit_watchdog(wd_opts));
    const auto arm = [submit_watchdog](const std::string& source, const std::string& text) {
        submit_watchdog->arm(SubmitWatchdogArmInfo{.source = source, .chars = static_cast<double>(str::utf16_length(text))});
    };

    // deliverInject is referenced by the startup gate before it is defined.
    const auto deliver_inject = std::make_shared<std::function<void(const std::string&, const InjectSource&)>>();

    StartupInjectGateOptions gate_opts;
    gate_opts.deliver = [deliver_inject](const std::string& text, const InjectSource& source) {
        (*deliver_inject)(text, source);
    };
    gate_opts.is_booted = [S] { return S->startup_boot_check(); };
    gate_opts.settle_ms = env_int(env_get(process_env, "LICTOR_STARTUP_INJECT_SETTLE_MS"), 1500);
    gate_opts.long_hold_ms = env_int(env_get(process_env, "LICTOR_STARTUP_INJECT_NOTIFY_MS"), 30'000);
    gate_opts.provider_name = provider.name;
    gate_opts.on_long_hold = [report_inject_problem](const StartupLongHold& info) {
        Json p = Json::object();
        p.set("held_count", Json(static_cast<double>(info.held)));
        p.set("waited_ms", Json(static_cast<double>(info.waited_ms)));
        p.set("startup_dialog", json_opt_string(info.dialog));
        report_inject_problem("lictor.inject.held_startup", p);
    };
    gate_opts.on_open = [S] {
        if (!S->stages) return;
        S->stages->screen_ready();
        if (S->prompt_unreadable) S->stages->prompt_refused();
    };
    gate_opts.on_dialog_stands = [S] {
        if (S->stages) S->stages->waiting_for_human();
    };
    gate_opts.on_drop = [report_inject_drop](const StartupInjectDrop& info) {
        report_inject_drop(InjectDrop{"startup_gate", info.reason, "session.inject", info.source,
                                      static_cast<double>(info.chars)});
    };
    gate_opts.log = log_line;
    const auto startup_inject_gate = std::make_shared<StartupInjectGate>(create_startup_inject_gate(gate_opts));

    PlanInitialPromptInput ip_in;
    ip_in.env = process_env;
    ip_in.provider = &provider;
    if (session_store && session_store->add_session_dir && injector) ip_in.session_dir = injector->session_dir();
    ip_in.user_args.assign(args.begin(), args.end());
    const InitialPromptPlan initial_prompt = plan_initial_prompt(ip_in);
    if (initial_prompt.kind == InitialPromptPlanKind::Argument) {
        S->saw_session_turn = true;
        err("lictor: initial prompt will be passed as a launch argument\n");
    } else if (initial_prompt.kind == InitialPromptPlanKind::Fallback) {
        err("lictor: initial prompt not passed as a launch argument (reason=" + initial_prompt.reason + ")\n");
        Json p = Json::object();
        p.set("reason", Json(initial_prompt.reason));
        report_inject_problem("lictor.initial_prompt.fallback", p);
        if (S->stages) {  // nobody else will type it in
            const auto text = read_initial_prompt(process_env);
            S->prompt_unreadable = !text;
            if (text) startup_inject_gate->submit(*text, std::string(kLaunchPromptSource));
        }
    }
    InitialPromptEchoFilterOptions echo_opts;
    if (initial_prompt.kind == InitialPromptPlanKind::Argument) echo_opts.delivered_text = initial_prompt.text;
    echo_opts.forward = [startup_inject_gate](const std::string& text, const std::optional<std::string>& source) {
        startup_inject_gate->submit(text, source);
    };
    echo_opts.log = log_line;
    const auto initial_prompt_echo = std::make_shared<InitialPromptEchoFilter>(create_initial_prompt_echo_filter(echo_opts));

    const auto pending_question_gate = std::make_shared<PendingQuestionGate>(
        [ctx, provider_ptr, arm, S](const std::string& text) {
            if (ctx->pty_writer) {
                provider_ptr->submit_inject(ctx->pty_writer, text);
                arm("pending-question-gate", text);
                S->saw_session_turn = true;
            }
        },
        log_line,
        [report_inject_drop](const InjectHoldDrop& info) {
            report_inject_drop(InjectDrop{"question_gate", info.reason, "session.inject", info.source, static_cast<double>(info.chars)});
        });
    // 許可の画面が開いている間も、 同じ gate で文を止める (permission_hold.hpp)。
    const auto permission_hold = std::make_shared<PermissionHold>(pending_question_gate);
    ctx->permission_hold = permission_hold;

    *deliver_inject = [ctx, provider_ptr, arm, S, pending_question_gate, permission_hold, report_inject_drop](
                          const std::string& safe, const InjectSource& source) {
        const auto chars = str::utf16_length(safe);
        if (!ctx->pty_writer) {
            err("lictor: dropped inject \xE2\x80\x94 pty not attached (source=" + log_safe_source(source) +
                ", bytes=" + std::to_string(chars) + ")\n");
            report_inject_drop(InjectDrop{"delivery", "pty_not_attached", "session.inject", source,
                                          static_cast<double>(chars)});
            return;
        }
        if (pending_question_gate->should_defer(safe, InjectHoldOrigin{bypasses_marker_hold(source), source})) {
            err("lictor: held inject from Concordia while question or permission pending (source=" + log_safe_source(source) + ")\n");
            return;
        }
        provider_ptr->submit_inject(ctx->pty_writer, safe);
        // 許可の画面が開いている間にここへ来るのは Enter だけの inject = 許可への答え。
        // user フレームは出ないので、 押し直しは仕掛けない。
        if (permission_hold->is_open()) {
            permission_hold->answered();
            return;
        }
        arm(log_safe_source(source), safe);
        S->saw_session_turn = true;
        err("lictor: injected " + std::to_string(chars) + " bytes from Concordia (source=" + log_safe_source(source) +
            ", provider=" + provider_ptr->name + ")\n");
    };

    // WS reactor — attach after ctx so the dispatcher reads live state.
    if (concordia) {
        const auto dispatch = std::make_shared<std::function<void(const Json&)>>();
        *dispatch = [ctx, provider_ptr, S, arm, report_inject_drop, initial_prompt_echo, startup_inject_gate,
                     pending_question_gate, pending_stat_instructions,
                     answers = std::weak_ptr<Sidecar>(sidecar)](const Json& msg) {
            ReactorContext rc;
            rc.meta = &ctx->meta;
            rc.title_state = &ctx->title_state;
            rc.notify_state = &ctx->notify_state;
            rc.conflict_mark = [ctx] { return ctx->conflict_state.title_mark; };
            rc.refresh_auto_title = [ctx] { apply_auto_title(*ctx, gather_repo_stat(ctx->meta.cwd)); };
            rc.own_session_id = ctx->session_id;
            rc.on_pending_task_hint = [ctx, pending_stat_instructions] {
                if (ctx->concordia && ctx->session_id && ctx->injector) {
                    rt::spawn([ctx, pending_stat_instructions] {
                        try {
                            refresh_pending_tasks_skill(*ctx->concordia, *ctx->session_id, *ctx->injector,
                                                        *pending_stat_instructions);
                        } catch (...) {
                        }
                    });
                }
            };
            rc.on_task_completion = [ctx](const TaskCompletion& tc) {
                TaskInquirySnapshot snap;
                snap.active_repos = resolve_active_repo_roots(!ctx->active_repo_state.last_list.empty()
                                                                  ? ctx->active_repo_state.last_list
                                                                  : std::vector<std::string>{ctx->meta.cwd});
                const auto stat = gather_repo_stat(ctx->active_repo_state.last_active.value_or(ctx->meta.cwd));
                snap.branch = stat.branch ? stat.branch : ctx->task_state.branch;
                snap.has_uncommitted_changes = stat.dirty;
                if (tc.pr_number) snap.recent_pr = RecentPr{*tc.pr_number, tc.outcome};
                snap.task = ctx->task_state.desc;
                const auto client = ctx->concordia;
                const auto sid = ctx->session_id;
                rt::spawn([client, sid, snap] {
                    try {
                        report_task_inquiry(client.get(), sid, snap);
                    } catch (...) {
                    }
                });
            };
            rc.handled = &S->handled;
            rc.on_drop = [report_inject_drop](const InjectDrop& drop) {
                err("lictor: ignored " + drop.event_type + " (reason=" + drop.reason + ", source=" + log_safe_source(drop.source) + ")\n");
                report_inject_drop(drop);
            };
            if (S->stages) rc.on_stop = [ctx, S] { end_session(ctx, S, "stopped-by-launcher"); };
            rc.on_inject = [initial_prompt_echo](const std::string& text, const std::optional<std::string>& source) {
                const std::string safe = sanitize_key_seq(text);
                if (safe.empty()) {
                    err("lictor: dropped inject \xE2\x80\x94 empty after sanitization (source=" + log_safe_source(source) +
                        ", bytes=" + std::to_string(str::utf16_length(text)) + ")\n");
                    return;
                }
                initial_prompt_echo->submit(safe, source);
            };
            rc.on_answer_permission = [answers](const std::string& request_id, const std::string& decision) {
                const auto to = answers.lock();
                if (!to) return;
                const auto answered = to->answer_permission(request_id, decision);
                if (!answered.handled) err("lictor: dropped a permission answer (already answered, timed out or unknown)\n");
                else if (answered.error) err("lictor: dropped a permission answer (" + *answered.error + ")\n");
            };
            rc.on_answer_question = [ctx, provider_ptr, S, arm, report_inject_drop, startup_inject_gate,
                                     pending_question_gate](const AnswerQuestion& aq) {
                const auto qid = static_cast<long long>(aq.question_id);
                const std::string early = sanitize_key_seq(aq.text);
                if (!early.empty() &&
                    hold_answer_until_ready(*startup_inject_gate, early,
                                            S->marker_question_ids.count(qid) || S->picker_question_ids.count(qid) ||
                                                S->locally_answered_marker_question_ids.count(qid) || S->unconfirmed_local_answers.count(qid)))
                    return;
                if (!ctx->pty_writer) {
                    S->handled.forget_answer(aq.question_id);
                    err("lictor: dropped answer \xE2\x80\x94 pty not attached (qid=" + js::to_string(Json(aq.question_id)) +
                        ")\n");
                    report_inject_drop(InjectDrop{"delivery", "pty_not_attached", "question.answered", std::nullopt,
                                                  static_cast<double>(str::utf16_length(aq.text))});
                    return;
                }
                S->saw_session_turn = true;
                // 質問への答えを本文で返すときも、 許可の画面が開いていれば止める。
                const auto held_for_permission = [&pending_question_gate](const std::string& safe, const char* source) {
                    return pending_question_gate->permission_open() && pending_question_gate->should_defer(safe, InjectHoldOrigin{true, source});
                };
                if (S->locally_answered_marker_question_ids.erase(qid)) return;
                // The registry took the answer typed here after all; somebody else's answer still goes in.
                if (const auto own = S->unconfirmed_local_answers.extract(qid); !own.empty() && is_same_answer(own.mapped(), aq.index, aq.text)) return;
                const std::string qid_text = js::to_string(Json(aq.question_id));
                if (S->marker_question_ids.count(qid)) {
                    S->marker_question_ids.erase(qid);
                    erase_open_marker(*S, qid);
                    pending_question_gate->resolve_question(marker_gate_id(qid));
                    const std::string safe = sanitize_key_seq(aq.text);
                    if (safe.empty() || held_for_permission(safe, "ask-marker-answer")) return;
                    provider_ptr->submit_inject(ctx->pty_writer, safe);
                    arm("ask-marker-answer", safe);
                    err("lictor: answered ask-marker question via text (qid=" + qid_text +
                        ", provider=" + provider_ptr->name + ")\n");
                    return;
                }
                if (S->picker_question_ids.count(qid)) {
                    S->picker_question_ids.erase(qid);
                    const double choice = aq.index + 1;
                    if (choice < 1 || choice > 50) return;
                    std::string seq;
                    try {
                        seq = build_answer_sequence(choice);
                    } catch (...) {
                        return;
                    }
                    ctx->pty_writer(seq);
                    err("lictor: confirmed AskUserQuestion picker via Concordia (answer_index=" +
                        js::to_string(Json(aq.index)) + ", provider=" + provider_ptr->name + ")\n");
                    return;
                }
                const std::string safe = sanitize_key_seq(aq.text);
                if (safe.empty() || held_for_permission(safe, "concordia-question-answer")) return;
                provider_ptr->submit_inject(ctx->pty_writer, safe);
                arm("concordia-question-answer", safe);
                err("lictor: answered Concordia-originated question via text (qid=" + qid_text +
                    ", provider=" + provider_ptr->name + ")\n");
            };
            react_to_event(msg, rc);
        };
        std::optional<std::string> run_id;
        if (const auto r = env_get(process_env, kDelegationRunIdEnv); r && !str::trim(*r).empty())
            run_id = str::trim(*r);
        const std::string cid = concordia->id;
        const auto collaboration = std::make_shared<SessionCollaboration>(
            cid, run_id,
            create_collaboration_transport(concordia->client->cfg.base_url, {},
                                           [client = concordia->client] { return client->concordia_auth_headers(); }),
            [dispatch, cid](const std::string& text) {
                Json ev = Json::object();
                ev.set("type", Json("session.inject"));
                ev.set("target_session_id", Json(cid));
                ev.set("text", Json(text));
                ev.set("source", Json("auto:collaboration"));
                (*dispatch)(ev);
            });
        ctx->collaboration = collaboration;
        concordia->channel.attach(SessionEventSink{
            [collaboration, dispatch](const Json& msg) {
                collaboration->on_event(msg);
                (*dispatch)(msg);
            },
            [collaboration] { collaboration->disconnected(); }});
    }

    // Periodic stat polling / live-state cron — only when Concordia is reachable.
    if (concordia) {
        const auto push = [ctx] {
            rt::spawn([ctx] {
                try {
                    push_stat(*ctx);
                } catch (...) {
                }
            });
        };
        const auto poll = [ctx] {
            rt::spawn([ctx] {
                try {
                    poll_live_state(*ctx);
                } catch (...) {
                }
            });
        };
        S->stat_timer = rt::set_interval(kStatIntervalMs, push);
        push();
        S->poll_timer = rt::set_interval(kPollIntervalMs, poll);
        poll();
    }

    const auto cleanup_shared = [S, submit_watchdog, startup_inject_gate, pending_question_gate, ctx, concordia,
                                 sidecar, injector] {
        if (S->shared_cleanup_done) return;
        S->shared_cleanup_done = true;
        if (S->stat_timer) rt::clear_timer(*S->stat_timer);
        if (S->poll_timer) rt::clear_timer(*S->poll_timer);
        submit_watchdog->stop();
        startup_inject_gate->stop();
        pending_question_gate->force_clear();
        if (ctx->collaboration) ctx->collaboration->dispose();
        if (concordia && concordia->channel.close) concordia->channel.close();
        sidecar->close();
        osc::reset_title();
        if (injector) injector->cleanup();
        if (S->agy_launch) S->agy_launch->dispose();
    };
    const std::string effective_binary = resolve_binary(provider);
    const auto report_cli_gone = [S, effective_binary, process_env](std::optional<int> exit_code) {
        if (!S->stages) return;
        if (proc::which(effective_binary, &process_env)) S->stages->cli_exited(exit_code);
        else S->stages->cli_missing();
    };
    const auto fail_start = [cleanup_shared, concordia, S, report_cli_gone] {
        if (S->stages) {
            report_cli_gone(std::nullopt);
            S->stages->flush(kStageFlushMs);
        }
        cleanup_shared();
        unregister_concordia_session(concordia);
    };

    err("lictor: wrapping " + provider.display_name + " (" + effective_binary + ")" +
        (concordia ? ", Concordia session " + concordia->id : std::string()) + "\n");

    proc::Env env;
    {
        proc::Env e = process_env;
        e["LICTOR_PORT"] = std::to_string(sidecar->port);
        e["LICTOR_PID"] = std::to_string(proc::self_pid());
        e["LICTOR_SESSION_START"] = meta.start_iso;
        e["LICTOR_PROVIDER"] = provider.name;
        env = strip_owner_stamp_env(
            pin_session_identity_env(strip_child_session_env(e, provider),
                                     concordia ? std::optional<std::string>(concordia->id) : std::nullopt));
    }
    env.erase(kInitialPromptEnv);
    env.erase(kLaunchUntilEnv);
    if (concordia) {
        if (meta.persona && meta.persona->is_object()) {
            const Json* nm = meta.persona->find("name");
            if (nm && js::truthy(*nm)) env["LICTOR_PERSONA_NAME"] = js::to_string(*nm);
        }
        if (meta.role_label && !meta.role_label->empty()) env["LICTOR_ROLE_LABEL"] = *meta.role_label;
    }
    if (provider.name == "codex") {
        const auto o = env_get(env, "CODEX_INTERNAL_ORIGINATOR_OVERRIDE");
        if (!o || o->empty())
            env["CODEX_INTERNAL_ORIGINATOR_OVERRIDE"] =
                codex_originator_marker(concordia ? std::optional<std::string>(concordia->id) : std::nullopt);
    }
    const std::string active_repos_state_dir = resolve_active_repos_dir(env);

    std::vector<std::string> base_args;
    if (provider.spawn_args) base_args = *provider.spawn_args;
    base_args.insert(base_args.end(), args.begin(), args.end());
    std::vector<std::string> provider_args = base_args;
    bool hooks_wired = false;
    if (injector && provider.name == "claude") {
        ClaudeSessionLaunchInput li;
        li.session_dir = injector->session_dir();
        li.add_session_dir = session_store && session_store->add_session_dir;
        li.user_args = base_args;
        if (concordia) {
            const std::string cwd = meta.cwd;
            li.hooks = [cwd, active_repos_state_dir] {
                return build_lictor_hook_settings(resolve_harness_guard(cwd), active_repos_state_dir,
                                                  current_lictor_command(), resolve_native_hook_command());
            };
        }
        const auto launch = prepare_claude_session_launch(li);
        provider_args = launch.args;
        hooks_wired = launch.hooks_wired;
        if (launch.settings_error) err("lictor: session settings write failed: " + *launch.settings_error + "\n");
    }
    if (hooks_wired && concordia) {
        const std::string boot_state_path = claude_transcript_state_path(active_repos_state_dir, concordia->id);
        const std::int64_t boot_since_ms = rt::now_ms();
        S->startup_boot_check = [boot_state_path, boot_since_ms] {
            return session_start_observed_since(boot_state_path, boot_since_ms);
        };
    }

    const auto grok_pin =
        resolve_grok_transcript_pin(provider, provider_args, meta.cwd, env, [] { return str::uuid(); });
    std::optional<std::string> pinned_transcript_path;
    if (grok_pin) {
        pinned_transcript_path = grok_pin->path;
        provider_args.insert(provider_args.begin(), grok_pin->args.begin(), grok_pin->args.end());
    }

    // ask marker activation and provider-specific steering.
    const auto ask_marker_plan = plan_ask_marker_activation(provider.name, concordia != nullptr, injector != nullptr);
    bool ask_marker_active = ask_marker_plan.enabled;
    std::string ask_marker_reason = ask_marker_plan.reason;
    const auto disable_ask_args =
        ask_user_question_disable_args(provider.name, concordia ? concordia->enrollment : std::nullopt);
    const bool ask_user_question_disabled = !disable_ask_args.empty();
    ctx->ask_user_question_disabled = ask_user_question_disabled;
    if (ask_marker_plan.injection == "claude-system-prompt") {
        try {
            if (!injector) throw std::runtime_error("activation plan requires session injector");
            const auto prompt_path = write_ask_marker_prompt(injector->session_dir(), ask_user_question_disabled);
            provider_args.push_back("--append-system-prompt-file");
            provider_args.push_back(prompt_path);
        } catch (const std::exception& e) {
            ask_marker_active = false;
            ask_marker_reason = std::string("system-prompt-write-failed:") + e.what();
        }
    }
    if (ask_user_question_disabled) {
        provider_args.insert(provider_args.end(), disable_ask_args.begin(), disable_ask_args.end());
        std::string joined;
        for (std::size_t i = 0; i < disable_ask_args.size(); ++i) joined += (i ? " " : "") + disable_ask_args[i];
        err("lictor: AskUserQuestion disabled for Cc spawn (" + joined + ")\n");
    }
    err("lictor: ask-marker provider=" + provider.name + " enabled=" + (ask_marker_active ? "true" : "false") +
        " reason=" + ask_marker_reason + "\n");

    const auto delegation_prompt = load_delegation_prompt(env);
    const std::optional<std::string> resumed_codex_thread_id =
        provider.name == "codex" ? explicit_codex_resume_thread_id(provider_args) : std::nullopt;
    std::optional<std::string> expected_codex_thread_id = resumed_codex_thread_id;
    const CodexTransport transport = provider.name == "codex"
                                         ? resolve_codex_transport(env, delegation_prompt.has_value())
                                         : CodexTransport::Legacy;
    std::optional<CodexSandboxMode> codex_sandbox;
    std::vector<std::string> codex_node_repl_args;
    if (provider.name == "codex") {
        try {
            codex_sandbox = codex_sandbox_from_env(env);
        } catch (...) {
            fail_start();
            throw;
        }
        codex_node_repl_args = node_repl_disable_args(codex_sandbox, config_declares_node_repl(read_codex_config_text(env)));
        if (codex_sandbox) {
            err("lictor: codex sandbox=" + *codex_sandbox +
                " node_repl=" + (codex_node_repl_args.empty() ? "not-configured" : "disabled") + "\n");
        }
    }

    if (provider.name == "codex" && transport == CodexTransport::AppServer) {
        if (resumed_codex_thread_id) {
            fail_start();
            throw std::runtime_error("Explicit Codex resume requires legacy transport; refusing to create a different thread");
        }
        StartCodexAppServerSessionOptions co;
        co.binary = effective_binary;
        co.cwd = meta.cwd;
        co.env = env;
        if (concordia) {
            co.concordia_base_url = concordia->client->cfg.session_url();
            co.concordia_headers = [client = concordia->client] { return client->session_auth_headers(); };
            co.lictor_session_id = concordia->id;
        } else {
            co.sink = std::make_shared<VolatileTranscriptSink>();
        }
        co.lictor_version = kLictorVersion;
        co.request_timeout_ms = env_int(env_get(env, "LICTOR_CODEX_APP_SERVER_REQUEST_TIMEOUT_MS"), 30'000);
        co.transcript_timeout_ms = env_int(env_get(env, "LICTOR_TRANSCRIPT_POST_TIMEOUT_MS"), 10'000);
        co.transcript_max_attempts = env_int(env_get(env, "LICTOR_TRANSCRIPT_MAX_ATTEMPTS"), 3);
        co.transcript_retry_base_ms = env_int(env_get(env, "LICTOR_TRANSCRIPT_RETRY_BASE_MS"), 100);
        co.transcript_max_queue = env_int(env_get(env, "LICTOR_TRANSCRIPT_MAX_QUEUE"), 1'000);
        co.on_diagnostic = [](const std::string& m) { err("lictor: codex app-server: " + m + "\n"); };
        co.sandbox = codex_sandbox;
        co.config_args = codex_app_server_config_args(provider_args);
        co.config_args.insert(co.config_args.end(), codex_node_repl_args.begin(), codex_node_repl_args.end());
        try {
            S->codex_app_server_session = start_codex_app_server_session(co);
        } catch (...) {
            fail_start();
            throw;
        }
        ctx->force_exit = [S] {
            if (S->codex_app_server_session) S->codex_app_server_session->client->terminate();
        };
        ctx->request_graceful_exit = [S](bool) {
            if (S->codex_app_server_session) S->codex_app_server_session->client->terminate();
        };

        if (delegation_prompt) {
            std::exception_ptr failure;
            try {
                RunCodexDelegationOptions ro;
                ro.prompt = delegation_prompt->text;
                ro.cwd = meta.cwd;
                ro.turn_timeout_ms =
                    env_int(env_get(env, "LICTOR_CODEX_APP_SERVER_TURN_TIMEOUT_MS"), 4 * 60 * 60 * 1'000);
                run_codex_delegation_turn(*S->codex_app_server_session, ro);
                close_codex_app_server_session(*S->codex_app_server_session);
            } catch (...) {
                failure = std::current_exception();
            }
            S->codex_app_server_session->client->terminate();
            fail_start();
            if (failure) std::rethrow_exception(failure);
            return;
        }

        expected_codex_thread_id = S->codex_app_server_session->identity.thread_id;
        S->codex_transcript_sink = S->codex_app_server_session->sink;
        try {
            S->codex_app_server_session->client->close();
        } catch (...) {
            S->codex_app_server_session->client->terminate();
            fail_start();
            throw;
        }
        provider_args.insert(provider_args.begin(), {"resume", *expected_codex_thread_id});
        err("lictor: Codex thread bound via app-server (" + *expected_codex_thread_id +
            "); starting interactive resume\n");
    }

    if (should_seed_workspace_trust({concordia != nullptr, concordia && concordia->enrollment.has_value(),
                                     provider.name})) {
        try {
            SeedWorkspaceTrustOptions so;
            so.cwd = platform::current_dir();
            if (seed_workspace_trust(so)) err("lictor: workspace trust pre-seeded\n");
        } catch (...) {
            err("lictor: workspace trust pre-seed failed\n");
        }
    }

    if (provider.name == "codex") {
        const auto sb = codex_sandbox_args(codex_sandbox);
        provider_args.insert(provider_args.end(), sb.begin(), sb.end());
        provider_args.insert(provider_args.end(), codex_node_repl_args.begin(), codex_node_repl_args.end());
    }
    if (provider.name == "agy" && concordia) {
        try {
            auto launch = prepare_agy_launch(provider_args, env);
            if (launch) {
                S->agy_launch = std::make_shared<AgyLaunch>(*launch);
            } else {
                err("lictor: agy transcript relay requires a Lictor-owned --log-file\n");
            }
        } catch (...) {
            err("lictor: could not create the private agy transcript binding log\n");
        }
    }
    if (initial_prompt.kind == InitialPromptPlanKind::Argument)
        provider_args.insert(provider_args.end(), initial_prompt.args.begin(), initial_prompt.args.end());

    std::string pty_file;
    std::vector<std::string> pty_args;
    if (is_windows()) {
        pty_file = env_get(process_env, "ComSpec").value_or("cmd.exe");
        pty_args = {"/d", "/s", "/c", effective_binary};
        pty_args.insert(pty_args.end(), provider_args.begin(), provider_args.end());
    } else {
        pty_file = effective_binary;
        pty_args = provider_args;
    }
    const std::string pty_term = normalize_pty_term(env_get(env, "TERM"));
    proc::Env pty_env = env;
    pty_env["TERM"] = pty_term;

    const auto size = console::size();
    std::shared_ptr<pty::Pty> child;
    try {
        pty::SpawnOptions so;
        so.name = pty_term;
        so.cols = size.cols;
        so.rows = size.rows;
        so.cwd = platform::current_dir();
        so.env = pty_env;
        child = pty::spawn(pty_file, pty_args, so);
    } catch (...) {
        fail_start();
        throw;
    }
    S->child = child;
    if (S->stages) S->stages->cli_started(static_cast<int>(child->pid()));

    ctx->pty_writer = [child](const std::string& data) { child->write(data); };
    ctx->force_exit = [child] { terminate_pty(child, "SIGTERM"); };
    ctx->request_graceful_exit = [S, child, env, provider_ptr](bool immediate) {
        if (immediate) {
            if (S->graceful_exit) S->graceful_exit->cancel();
            terminate_pty(child, "SIGTERM");
            return;
        }
        if (S->graceful_exit) return;
        GracefulExitOptions go;
        go.last_activity_ms = [S, provider_ptr]() -> std::optional<std::int64_t> {
            if (!S->transcript_tail) return std::nullopt;
            const auto p = S->transcript_tail->get_transcript_path();
            if (!p) return std::nullopt;
            const auto main = fsx::mtime_ms(*p);
            if (!main) return std::nullopt;
            if (provider_ptr->name == "agy") {
                const auto wal = fsx::mtime_ms(*p + "-wal");
                if (wal) return std::max(*main, *wal);
            }
            return main;
        };
        go.kill = [child] { terminate_pty(child, "SIGTERM"); };
        go.idle_ms = env_int(env_get(env, "LICTOR_SESSION_END_IDLE_KILL_MS"), 300'000);
        go.max_wait_ms = env_int(env_get(env, "LICTOR_SESSION_END_MAX_WAIT_MS"), 1'800'000);
        go.check_ms = env_int(env_get(env, "LICTOR_SESSION_END_CHECK_MS"), 30'000);
        go.log = log_line;
        S->graceful_exit = schedule_graceful_exit(go);
    };

    // Delegation prompt auto-inject (legacy transport only).
    if (delegation_prompt && transport == CodexTransport::Legacy &&
        !initial_prompt_echo->is_delivered(delegation_prompt->text)) {
        DelegationInjectorDeps dd;
        dd.prompt = *delegation_prompt;
        dd.submit = [provider_ptr, child, arm, S](const std::string& text) {
            provider_ptr->submit_inject([child](const std::string& d) { child->write(d); }, text);
            arm("delegation-prompt", text);
            S->saw_session_turn = true;
        };
        dd.delay_ms = delegation_inject_delay_ms(env);
        dd.verify_ms = concordia ? static_cast<double>(delegation_inject_verify_ms(env)) : 0.0;
        dd.max_attempts = static_cast<double>(delegation_inject_max_attempts(env));
        dd.clear_input = [child](const std::string& data) { child->write(data); };
        dd.log = log_line;
        S->delegation_injector = create_delegation_injector(dd);
    }

    // Transcript tail — relay the provider's transcript to Concordia.
    if (concordia) {
        const std::string concordia_base_url = concordia->client->cfg.session_url();
        TranscriptTailOptions to;
        to.cwd = meta.cwd;
        to.session_id = concordia->id;
        to.concordia_base_url = concordia_base_url;
        to.concordia_headers = [client = concordia->client] { return client->session_auth_headers(); };
        to.provider = provider;
        to.agy_launch = S->agy_launch;
        to.expected_codex_thread_id = expected_codex_thread_id;
        to.resumed_codex_thread_id = resumed_codex_thread_id;
        if (resumed_codex_thread_id) {
            if (const auto since = rt::parse_iso_ms(meta.start_iso)) to.resume_relay_since_ms = static_cast<double>(*since);
        }
        if (provider.name == "codex") to.expected_codex_originator = env_get(env, "CODEX_INTERNAL_ORIGINATOR_OVERRIDE");
        to.transcript_sink = S->codex_transcript_sink;
        to.on_relay_error = [provider_ptr, transport, child](std::exception_ptr e) {
            err("lictor: transcript relay failed: " + error_message(e) + "\n");
            if (provider_ptr->name == "codex" && transport == CodexTransport::AppServer) terminate_pty(child, "SIGTERM");
        };
        to.on_question_open = [pending_question_gate](const std::string& qid) { pending_question_gate->open_question(qid); };
        to.on_question_resolved = [pending_question_gate, permission_hold](const std::string& qid) {
            pending_question_gate->resolve_question(qid);
            permission_hold->note_tool_result(qid);
        };
        to.ask_marker_enabled = ask_marker_active;
        to.ask_user_question_disabled = ask_user_question_disabled;
        to.pinned_transcript_path = pinned_transcript_path;
        if (provider.name == "claude")
            to.lictor_transcript_state_path = claude_transcript_state_path(active_repos_state_dir, concordia->id);
        {
            const auto client = concordia->client;
            const std::string id = concordia->id;
            to.on_authoritative_transcript_path = [client, id](const std::string& path) {
                SessionPatch patch;
                patch.transcript_path = std::optional<std::string>(path);
                client->patch_session(id, patch);
            };
        }
        to.on_user_message = [submit_watchdog, S, ctx] {
            submit_watchdog->note_user_message();
            if (S->stages) S->stages->prompt_arrived();
            if (S->delegation_injector) S->delegation_injector->note_user_message();
            if (ctx->collaboration) ctx->collaboration->set_ready();
        };
        if (S->stages) to.on_line = [stages = S->stages](const std::string& line) { stages->transcript_line(line); };
        to.on_picker_question_registered = [S](double qid) {
            S->picker_question_ids.insert(static_cast<long long>(qid));
        };
        to.on_ask_marker_posted = [S, pending_question_gate](double qid_d, const AskMarker& marker) {
            const auto qid = static_cast<long long>(qid_d);
            S->marker_question_ids.insert(qid);
            auto& v = S->open_marker_questions;
            const auto it = std::find_if(v.begin(), v.end(), [qid](const auto& e) { return e.first == qid; });
            if (it != v.end()) {
                it->second = marker;
            } else {
                v.emplace_back(qid, marker);
            }
            pending_question_gate->open_question(marker_gate_id(qid), "automatic");
        };
        {
            const std::string id = concordia->id;
            to.on_user_reply = [S, pending_question_gate, concordia_base_url, id,
                                client = concordia->client](const std::string& text) {
                if (S->open_marker_questions.empty() || str::trim(text).empty()) return;
                const auto entry = S->open_marker_questions.back();
                const long long qid = entry.first;
                const auto body = build_text_answer_body(static_cast<double>(qid), text, entry.second);
                if (!body) return;
                erase_open_marker(*S, qid);
                S->marker_question_ids.erase(qid);
                S->locally_answered_marker_question_ids.insert(qid);
                pending_question_gate->resolve_question(marker_gate_id(qid));
                const AnswerQuestionBody b = *body;
                rt::spawn([S, concordia_base_url, id, b, qid, auth = client->session_auth_headers()] {
                    const AnswerPost posted = post_answer_question(concordia_base_url, id, b, auth);
                    if (posted != AnswerPost::accepted) {
                        // Still in the set: its question.answered has not come yet, and may do so late.
                        if (S->locally_answered_marker_question_ids.erase(qid) && posted == AnswerPost::unknown)
                            S->unconfirmed_local_answers.insert_or_assign(qid, b);
                        try {
                            post_resolve_question(concordia_base_url, id, static_cast<double>(qid), auth);
                        } catch (...) {
                        }
                    }
                });
            };
        }
        to.is_session_active = [S] { return S->saw_session_turn; };
        S->transcript_tail = start_transcript_tail(std::move(to));
        const TranscriptTailHandle tail = *S->transcript_tail;
        ctx->get_claude_session_id = [tail] { return tail.get_session_uuid(); };
        ctx->get_transcript = [tail](int limit, bool raw) {
            TranscriptReadResult recent = tail.read_recent(limit, raw);
            keep_newest(recent, kMaxTranscriptBytes);
            return recent.to_json();
        };
        ctx->repin_transcript = [tail] {
            const auto r = tail.force_rediscover();
            return RepinResult{r.ok, r.path};
        };
    }

    // Terminal stdin / resize.
    S->stdin_tty = console::stdin_is_tty();
    if (S->stdin_tty) {
        try {
            S->stdin_was_raw = console::is_raw();
            console::set_raw_mode(true);
        } catch (...) {
        }
    }

    const auto cleanup_session_resources = [S, cleanup_shared] {
        if (S->transcript_tail) S->transcript_tail->stop();
        if (S->graceful_exit) S->graceful_exit->cancel();
        cleanup_shared();
        if (S->session_resources_cleaned) return;
        S->session_resources_cleaned = true;
        console::stop_stdin();
        if (S->resize_id) console::off_resize(*S->resize_id);
        if (S->stdin_tty) {
            try {
                console::set_raw_mode(S->stdin_was_raw);
            } catch (...) {
            }
        }
    };

    {
        ShutdownDependencies sd;
        sd.on_start = [S] { S->shutdown_requested = true; };
        sd.unregister = [ctx, S] {
            if (S->stages) S->stages->flush(kStageFlushMs);  // before the registry sees the session leave
            if (ctx->concordia && ctx->session_id) ctx->concordia->unregister(*ctx->session_id);
        };
        sd.is_cli_alive = [S] { return !S->child_exited; };
        sd.kill = [S, child] {
            if (S->graceful_exit) S->graceful_exit->cancel();
            ProcessTreeTerminationOptions po;
            po.terminate_direct = [child] { terminate_pty(child, "SIGTERM"); };
            terminate_process_tree(child->pid(), po);
        };
        sd.flush = [S] {
            if (S->transcript_tail) S->transcript_tail->stop();
            if (S->codex_transcript_sink) S->codex_transcript_sink->flush();
        };
        sd.archive = [S, ctx, provider_ptr, active_repos_state_dir](const std::string& reason) -> std::optional<std::string> {
            SessionArchiveOptions ao;
            ao.session_id = ctx->session_id.value_or("lictor-" + std::to_string(proc::self_pid()));
            if (ctx->get_claude_session_id) ao.claude_session_id = ctx->get_claude_session_id();
            ao.meta = ctx->meta;
            ao.active_repos = resolve_active_repo_roots(!ctx->active_repo_state.last_list.empty()
                                                            ? ctx->active_repo_state.last_list
                                                            : std::vector<std::string>{ctx->meta.cwd});
            ao.reason = reason;
            if (provider_ptr->name != "agy" && S->transcript_tail)
                ao.transcript_path = S->transcript_tail->get_transcript_path();
            ao.state_dir = active_repos_state_dir;
            S->archived.reset();
            S->archived = archive_session_log(ao).path;
            return S->archived;
        };
        sd.report_session_end_done = [ctx, S] {
            if (S->stages) {
                S->stages->closed(S->archived);
                S->stages->flush(kStageFlushMs);
            }
            if (ctx->concordia && ctx->session_id) ctx->concordia->report_session_end_done(*ctx->session_id);
        };
        sd.cleanup = cleanup_session_resources;
        sd.schedule_exit = [] { rt::set_timeout(50, [] { rt::exit_process(0); }); };
        sd.warn = log_line;
        ctx->shutdown = std::make_shared<SessionShutdown>(std::move(sd));
        if (S->stop_asked) end_session(ctx, S, "stopped-by-launcher");
    }

    // pty → real terminal stdout.
    S->workspace_trust_pending = concordia && concordia->enrollment.has_value();
    child->on_data = [S, startup_inject_gate, provider_ptr, child](std::string_view view) {
        const std::string data(view);
        if (S->transcript_tail && S->transcript_tail->observe_terminal) S->transcript_tail->observe_terminal(data);
        if (S->delegation_injector) S->delegation_injector->notify_data();
        startup_inject_gate->note_output(data);
        try {
            osc::stdout_terminal().write(data);
        } catch (...) {
        }
        if (S->workspace_trust_pending) {
            S->workspace_trust_output += data;
            if (S->workspace_trust_output.size() > 32'768)
                S->workspace_trust_output.erase(0, S->workspace_trust_output.size() - 32'768);
            const auto keys = detached_workspace_trust_prompt(provider_ptr->name, S->workspace_trust_output);
            if (keys) {
                S->workspace_trust_pending = false;
                S->workspace_trust_output.clear();
                err("lictor: auto-confirming " + provider_ptr->name +
                    " workspace trust for detached Concordia spawn (keys=" + std::to_string(keys->size()) + ")\n");
                for (std::size_t i = 0; i < keys->size(); ++i) {
                    const std::string key = (*keys)[i];
                    rt::set_timeout(static_cast<int>(250 + i * 200), [child, key] {
                        try {
                            child->write(key);
                        } catch (...) {
                        }
                    });
                }
            }
        }
    };

    const std::function<void()> signal_user_activity =
        concordia ? create_user_activity_signal(UserActivitySignalDeps{
                        [client = concordia->client, id = concordia->id] {
                            rt::spawn([client, id] {
                                try {
                                    client->event(id, ConcordiaEventPayload{"user_activity", std::nullopt, std::nullopt});
                                } catch (...) {
                                }
                            });
                        },
                        {},
                        2000})
                  : std::function<void()>([] {});
    console::read_stdin([S, child, signal_user_activity, permission_hold](std::string_view chunk) {
        signal_user_activity();
        if (chunk.find('\r') != std::string_view::npos) S->saw_session_turn = true;
        permission_hold->note_local_keys(chunk);
        try {
            child->write(chunk);
        } catch (...) {
        }
    });
    S->resize_id = console::on_resize([child] {
        const auto s = console::size();
        try {
            child->resize(s.cols, s.rows);
        } catch (...) {
        }
    });

    const auto cleanup = [S, cleanup_session_resources, concordia] {
        if (S->stages) S->stages->flush(kStageFlushMs);  // before the registry sees the session leave
        if (S->transcript_tail) S->transcript_tail->stop();
        if (S->graceful_exit) S->graceful_exit->cancel();
        if (S->codex_transcript_sink) {
            try {
                S->codex_transcript_sink->flush();
            } catch (const std::exception& e) {
                err(std::string("lictor: transcript flush failed during cleanup: ") + e.what() + "\n");
            }
        }
        cleanup_session_resources();
        if (concordia) {
            try {
                const auto reply = concordia->client->unregister(concordia->id);
                if (reply && reply->is_object()) {
                    const Json* report = reply->find("report");
                    if (report && js::truthy(*report)) {
                        const std::string text = report->is_string() ? report->as_string() : js::stringify(*report, 2);
                        err("\nlictor: Concordia session report \xE2\x80\x94\n" + text + "\n");
                    }
                }
            } catch (...) {
            }
        }
    };

    child->on_exit = [S, cleanup, report_cli_gone](int exit_code, std::optional<int> signal) {
        S->child_exited = true;
        if (S->shutdown_requested) return;
        report_cli_gone(exit_code);
        ExitDeadlineOptions eo;
        eo.cleanup = cleanup;
        eo.warn = log_line;
        eo.exit = [exit_code, signal] {
            if (signal && !is_windows()) reraise_signal(*signal);
            rt::exit_process(exit_code);
        };
        exit_after_cleanup(std::move(eo));
    };

    // OS-level signals to lictor itself: forward to the pty, onExit cleans up.
    const auto forward = [S, child](const std::string& sig) {
        return [S, child, sig] {
            if (S->child_exited) return;
            try {
                terminate_pty(child, sig);
            } catch (...) {
            }
        };
    };
    signals::on("SIGINT", forward("SIGINT"));
    signals::on("SIGTERM", forward("SIGTERM"));
    if (!is_windows()) signals::on("SIGHUP", forward("SIGHUP"));

    child->start();

    // The Node event loop kept the process alive; here the caller waits until
    // the exit handler (or /v1/shutdown) ends the process.
    rt::Deferred<int> forever;
    forever.get();
}

}  // namespace lictor
