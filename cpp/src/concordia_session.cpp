// Domain: session-coordination
#include "lictor/concordia_session.hpp"

#include <array>
#include <cstdio>

#include "lictor/delegation_inject.hpp"
#include "lictor/inject_report.hpp"
#include "lictor/repo_origin.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_secret.hpp"
#include "lictor/spawn_context.hpp"
#include "lictor/stat.hpp"

namespace lictor {

namespace {
// Upper bound for waiting on the WebSocket right after registration.
constexpr int kSessionChannelOpenWaitMs = 1000;

void merge_into(Json& dst, const Json& src) {
    for (const auto& [k, v] : src.members()) dst.set(k, v);
}
}  // namespace

bool launch_ticket_refused(const ConcordiaError& refusal, const proc::Env& env) {
    if (refusal.kind != ConcordiaError::Kind::rejected || (refusal.status != 401 && refusal.status != 409)) return false;
    // Inside a wrapped CLI the ticket is only inherited: whoever types `lictor` there starts work of their own.
    if (const auto outer = env.find("LICTOR_PID"); outer != env.end() && !str::trim(outer->second).empty()) return false;
    return concordia_spawn_session_metadata(env).find("concordia_spawn_id") != nullptr;
}

void unregister_concordia_session(const std::shared_ptr<ConcordiaSlot>& concordia) {
    if (!concordia) return;
    try {
        const auto reply = concordia->client->unregister(concordia->id);
        if (!reply) return;
        const Json* report = reply->is_object() ? reply->find("report") : nullptr;
        if (!report || !js::truthy(*report)) return;
        const std::string text = report->is_string() ? report->as_string() : js::stringify(*report, 2);
        std::fputs(("\nlictor: Concordia session report\n" + text + "\n").c_str(), stderr);
    } catch (...) {
    }
}

std::shared_ptr<ConcordiaSlot> try_register_concordia(const Meta& meta, const ProviderConfig& provider,
                                                      const ProviderRuntimeMetadata& runtime_metadata,
                                                      const ConcordiaRegistrationExtras& extras) {
    const ConcordiaConfig cfg = load_concordia_config();
    if (!cfg.enabled) return nullptr;
    auto client = std::make_shared<ConcordiaClient>(cfg);
    const std::string id = "lictor-" + str::uuid();
    try {
        const RepoStat stat0 = gather_repo_stat(meta.cwd);
        const Json spawn_metadata = concordia_spawn_session_metadata(proc::current_env());
        std::optional<std::string> enrollment;
        if (const Json* e = spawn_metadata.find("concordia_spawn_id"); e && e->is_string()) enrollment = e->as_string();

        ConcordiaSessionRegister reg;
        reg.id = id;
        reg.provider = provider.concordia_provider;
        reg.repo_path = meta.cwd;
        reg.host = meta.hostname;
        if (stat0.branch) reg.branch = std::optional<std::string>(*stat0.branch);
        if (extras.transcript_path && !extras.transcript_path->empty())
            reg.transcript_path = std::optional<std::string>(*extras.transcript_path);
        Json md = Json::object();
        md.set("lictor_pid", static_cast<double>(meta.lictor_pid));
        md.set("parent_pid", static_cast<double>(meta.parent_pid));
        md.set("wt_session", json_opt_string(meta.wt_session));
        md.set("start_iso", meta.start_iso);
        md.set("platform", meta.platform);
        md.set("wrapped_by", "lictor");
        merge_into(md, runtime_metadata.to_json());
        merge_into(md, delegation_session_metadata(proc::current_env()));
        merge_into(md, spawn_metadata);
        if (extras.metadata) merge_into(md, *extras.metadata);
        reg.metadata = md;
        // withRepoOrigin adds repo_origin last; our serializer has a fixed
        // position for it (the key order does not matter to Concordia).
        reg.repo_origin = read_repo_origin(meta.cwd);

        const RegisteredSession registered = client->register_session(reg, extras.owner_stamp);
        const std::string sid = registered.id;
        auto report = create_inject_reporter(
            [client, sid]() -> std::optional<InjectReportTarget> {
                InjectReportTarget t;
                t.event = [client](const std::string& s, const ConcordiaEventPayload& p) { client->event(s, p); };
                t.session_id = sid;
                return t;
            },
            provider.name);
        SessionEventRelayOptions ro;
        ro.on_drop = [report](const InjectDrop& drop) { report(kInjectDroppedKind, inject_drop_payload(drop)); };
        ro.log = [](const std::string& m) { std::fputs(("lictor: " + m + "\n").c_str(), stderr); };
        SessionChannel channel = open_session_channel(*client, sid, enrollment, std::move(ro), extras.fallback);
        channel.wait_until_open(kSessionChannelOpenWaitMs);

        auto slot = std::make_shared<ConcordiaSlot>();
        slot->client = client;
        slot->id = sid;
        slot->enrollment = enrollment;
        slot->persona = registered.persona;
        slot->role_label = registered.role_label;
        slot->channel = std::move(channel);
        return slot;
    } catch (const std::exception& e) {
        const auto* refusal = dynamic_cast<const ConcordiaError*>(&e);
        if (extras.starts_cli && refusal && launch_ticket_refused(*refusal, proc::current_env())) {
            throw LaunchTicketRefused("the registry turned this launch down (HTTP " + std::to_string(refusal->status) +
                                      "): its launch ticket is unknown or already used. Not starting the CLI, so that the "
                                      "same work does not run twice; launch it again from where it was started.");
        }
        std::fputs((std::string("lictor: Concordia registration failed (") +
                    redact_secrets(e.what(), std::array{extras.owner_stamp}) +
                    "); continuing without coordinator integration.\n")
                       .c_str(),
                   stderr);
        return nullptr;
    }
}

void poll_discord_channels(SidecarContext& ctx, ConcordiaClient& client, const std::string& session_id) {
    int delay = 500;
    for (int attempt = 0; attempt < 8; ++attempt) {
        try {
            const DiscordChannels channels = client.discord_channels(session_id);
            ctx.meta.discord = channels;
            if (channels.session_channel_id && !channels.session_channel_id->empty()) return;
        } catch (...) {
            return;
        }
        rt::sleep_ms(delay);
        delay = std::min(delay * 2, 5000);
    }
}

}  // namespace lictor
