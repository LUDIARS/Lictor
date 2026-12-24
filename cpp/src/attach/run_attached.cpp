// Domain: bridge-attach
#include "lictor/attach/run_attached.hpp"

#include <cstdio>

#include "lictor/attach/attach_args.hpp"
#include "lictor/attach/attach_mailbox.hpp"
#include "lictor/attach/attach_policy.hpp"
#include "lictor/attach/attach_reactor.hpp"
#include "lictor/attach/attach_registry.hpp"
#include "lictor/attach/attach_runtime.hpp"
#include "lictor/concordia_session.hpp"
#include "lictor/live_state.hpp"
#include "lictor/meta.hpp"
#include "lictor/platform.hpp"
#include "lictor/provider.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_secret.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/signals.hpp"

namespace lictor::attach {

namespace {
// Interval of the claude liveness check.
constexpr int kClaudeWatchIntervalMs = 5000;

void log(const std::string& message) {
    std::fputs((rt::iso_now() + " lictor-attach: " + message + "\n").c_str(), stderr);
}

const ProviderConfig& claude_provider() {
    const ProviderConfig* p = get_provider("claude");
    if (!p) throw std::runtime_error("claude provider missing");
    return *p;
}

[[noreturn]] void attach(const AttachTarget& target, const std::string& dir,
                         const std::optional<std::string>& owner_stamp) {
    auto ctx = std::make_shared<SidecarContext>();
    Meta meta = gather_base_meta();
    meta.cwd = target.cwd;
    meta.provider = claude_provider().name;
    AttachRuntimeInput ri;
    ri.claude_pid = target.claude_pid;
    ri.hook_model = target.model;
    ri.env = proc::current_env();
    const auto runtime = resolve_attach_runtime(ri);
    log("runtime model=" + runtime.model.value_or("(unknown)") + " effort=" + runtime.effort.value_or("(unknown)"));
    ConcordiaRegistrationExtras extras;
    extras.transcript_path = target.transcript_path;
    extras.owner_stamp = owner_stamp;
    extras.metadata = Json::object({{"lictor_mode", kAttachMode},
                                    {"claude_session_id", target.claude_session_id},
                                    {"claude_pid", static_cast<double>(target.claude_pid)},
                                    {"claude_environment_kind", json_opt_string(target.environment_kind)}});
    auto concordia = try_register_concordia(meta, claude_provider(), runtime, extras);
    if (concordia) {
        meta.session_id = concordia->id;
        meta.persona = concordia->persona;
        meta.role_label = concordia->role_label;
    }

    const auto mailbox_opt = mailbox_paths(dir, target.claude_session_id);
    if (!mailbox_opt) throw std::runtime_error("invalid claude session id");
    const MailboxPaths mailbox = *mailbox_opt;
    prepare_mailbox(mailbox);

    auto stop = std::make_shared<std::function<void(const std::string&)>>([](const std::string&) {});
    ctx->meta = meta;
    ctx->concordia = concordia ? concordia->client : nullptr;
    if (concordia) ctx->session_id = concordia->id;
    ctx->role_label = meta.role_label;
    ctx->pending_stat_instructions = std::make_shared<PendingStatInstructions>();
    const std::string claude_sid = target.claude_session_id;
    ctx->get_claude_session_id = [claude_sid]() -> std::optional<std::string> { return claude_sid; };
    // A stop request never stops claude itself; only Lictor leaves.
    ctx->force_exit = [stop] { (*stop)("force-exit"); };
    ctx->request_graceful_exit = [stop](bool) { (*stop)("graceful-exit"); };

    auto sidecar = start_sidecar(ctx);
    if (concordia) {
        auto client = concordia->client;
        const std::string sid = concordia->id;
        const int port = sidecar->port;
        rt::spawn([client, sid, port] {
            try {
                SessionPatch p;
                p.metadata = Json::object({{"lictor_port", port}});
                client->patch_session(sid, p);
            } catch (const std::exception& e) {
                log(std::string("failed to publish lictor_port (") + e.what() + ")");
            }
        });
        rt::spawn([ctx, client, sid] { poll_discord_channels(*ctx, *client, sid); });
        auto dispatch = create_attach_dispatch(ctx, mailbox, log);
        concordia->channel.attach({dispatch, [] {}});
    }

    AttachRecord record;
    record.claude_session_id = target.claude_session_id;
    record.claude_pid = target.claude_pid;
    record.lictor_pid = proc::self_pid();
    record.port = sidecar->port;
    if (concordia) record.concordia_session_id = concordia->id;
    record.cwd = target.cwd;
    record.started_at = meta.start_iso;
    write_attach_record(dir, record);
    log("attached to claude " + target.claude_session_id + " (pid=" + std::to_string(target.claude_pid) +
        "), sidecar port " + std::to_string(sidecar->port) +
        (concordia ? ", Concordia session " + concordia->id : std::string(", Concordia unavailable")));

    std::vector<rt::TimerId> timers;
    const long long claude_pid = target.claude_pid;
    timers.push_back(rt::set_interval(kClaudeWatchIntervalMs, [stop, claude_pid] {
        if (!is_pid_alive(claude_pid)) (*stop)("claude exited");
    }));
    if (concordia) {
        timers.push_back(rt::set_interval(kStatIntervalMs, [ctx] { push_stat(*ctx); }));
        timers.push_back(rt::set_interval(kPollIntervalMs, [ctx] { poll_live_state(*ctx); }));
        rt::spawn([ctx] { push_stat(*ctx); });
        rt::spawn([ctx] { poll_live_state(*ctx); });
    }

    auto stopping = std::make_shared<bool>(false);
    *stop = [stopping, timers, concordia, sidecar, dir, target, mailbox](const std::string& reason) {
        if (*stopping) return;
        *stopping = true;
        log("detaching (" + reason + ")");
        for (auto t : timers) rt::clear_timer(t);
        if (concordia) concordia->channel.close();
        sidecar->close();
        remove_attach_record(dir, target.claude_session_id, proc::self_pid());
        // Nobody reads the mailbox once claude is gone; keep it while claude lives.
        if (!is_pid_alive(target.claude_pid)) remove_mailbox(mailbox);
        unregister_concordia_session(concordia);
        rt::exit_process(0);
    };
    signals::on("SIGINT", [stop] { (*stop)("SIGINT"); });
    signals::on("SIGTERM", [stop] { (*stop)("SIGTERM"); });

    // The process lives on its timers and sockets; park the main thread.
    for (;;) rt::sleep_ms(60 * 60 * 1000);
}
}  // namespace

int run_attached(const std::vector<std::string>& argv) {
    rt::JsScope js;
    // Before anything reads the environment or starts a child.
    const auto owner_stamp = take_owner_stamp_from_process();
    const AttachTarget target = parse_attach_args(argv);
    AttachDirInput di;
    di.env = proc::current_env();
    di.cwd = target.cwd;
    const auto dir = resolve_attach_dir(di);
    if (!dir) {
        log("workspace root unresolved; not attaching");
        rt::exit_process(1);
    }
    prepare_attach_dir(*dir);
    // Never a second one for the same claude session (SessionStart also fires on resume / compact).
    const auto existing = read_live_attach_record(*dir, target.claude_session_id);
    if (existing && existing->lictor_pid != proc::self_pid()) {
        log("already attached (lictor_pid=" + std::to_string(existing->lictor_pid) + ")");
        return 0;
    }
    if (!is_pid_alive(target.claude_pid)) {
        log("claude pid " + std::to_string(target.claude_pid) + " is not alive; not attaching");
        return 0;
    }
    attach(target, *dir, owner_stamp);
}

}  // namespace lictor::attach
