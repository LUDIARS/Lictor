// Domain: session-coordination
#include "lictor/live_state.hpp"

#include <cstdio>

#include "lictor/active_repos.hpp"
#include "lictor/conflict_watcher.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/memory_loader.hpp"
#include "lictor/pending_tasks.hpp"
#include "lictor/repo_origin.hpp"
#include "lictor/session_state_skill.hpp"
#include "lictor/task_relay.hpp"

namespace lictor {

namespace {
constexpr const char* kSessionContextSkillName = "lictor-session-context";

void warn(const std::string& m) { std::fputs(("lictor: " + m + "\n").c_str(), stderr); }

bool registered(const SidecarContext& ctx) { return ctx.concordia && ctx.session_id && !ctx.session_id->empty(); }
}  // namespace

void apply_auto_title(SidecarContext& ctx, const RepoStat& stat) {
    // never-throw: a stale title is better than stopping the caller.
    try {
        if (is_notify_stale(ctx.notify_state)) {
            ctx.notify_state.mark.reset();
            ctx.notify_state.expires_at.reset();
        }
        AutoTitleOptions in;
        in.persona = ctx.meta.persona;
        in.role_label = ctx.role_label;
        in.stat = stat;
        in.cwd = ctx.meta.cwd;
        apply_title_with_marks(ctx.title_state, in, {ctx.conflict_state.title_mark, ctx.notify_state.mark});
    } catch (const std::exception& e) {
        warn(std::string("applyAutoTitle best-effort failed: ") + e.what());
    }
}

void sync_session_context_skill(SkillInjector& injector, const std::string& cwd) {
    try {
        const std::string mem_dir = memory_dir_for_cwd(cwd);
        const std::string repo_leaf = repo_leaf_from_cwd(cwd);
        const auto matches = find_repo_memories(mem_dir, repo_leaf, 3);
        if (matches.empty()) {
            injector.delete_skill(kSessionContextSkillName);
            return;
        }
        injector.write_skill(kSessionContextSkillName,
                             render_skill_md({kSessionContextSkillName,
                                              "Repo-relevant memory matches for " + repo_leaf +
                                                  " (lictor-scoped, this session only)",
                                              render_memory_digest(matches)}));
    } catch (const std::exception& e) {
        warn(std::string("skill seed (memory) failed: ") + e.what());
    }
}

void push_stat(SidecarContext& ctx) {
    if (!registered(ctx)) return;
    try {
        const std::string cwd = ctx.active_repo_state.last_active.value_or(ctx.meta.cwd);
        const RepoStat stat = gather_repo_stat(cwd);
        apply_auto_title(ctx, stat);
        if (ctx.injector) write_session_state_skill(*ctx.injector, stat);
        auto client = ctx.concordia;
        const std::string sid = *ctx.session_id;
        client->stat(sid, stat.to_json());
    } catch (const std::exception& e) {
        warn(std::string("pushStat best-effort failed: ") + e.what());
    }
}

void poll_live_state(SidecarContext& ctx) {
    if (!registered(ctx)) return;
    auto client = ctx.concordia;
    const std::string sid = *ctx.session_id;

    // active-repo relay (v0.8)
    std::optional<std::string> claude_sid;
    if (ctx.get_claude_session_id) claude_sid = ctx.get_claude_session_id();
    std::string active_cwd = ctx.meta.cwd;
    std::vector<std::string> active_repos;
    if (claude_sid && !claude_sid->empty()) {
        const std::string state_dir = resolve_active_repos_dir();
        active_repos = read_active_repos(active_repos_path(state_dir, *claude_sid));
        active_cwd = pick_active_repo(active_repos, ctx.meta.cwd);
    }
    const bool active_changed = !ctx.active_repo_state.last_active || active_cwd != *ctx.active_repo_state.last_active;
    const bool list_changed = active_repos != ctx.active_repo_state.last_list;
    if (active_changed) {
        ctx.meta.cwd = active_cwd;
        if (ctx.injector) sync_session_context_skill(*ctx.injector, active_cwd);
    }
    if (active_changed || list_changed) {
        const auto previous = ctx.active_repo_state.last_active;
        const auto canonical = resolve_active_repo_roots(active_repos);
        ctx.active_repo_state.last_active = active_cwd;
        ctx.active_repo_state.last_list = active_repos;
        try {
            SessionPatch patch;
            if (active_changed) {
                patch.repo_path = active_cwd;
                patch.repo_origin = read_repo_origin(active_cwd);
            }
            patch.active_repos = canonical;
            client->patch_session(sid, patch);
            ConcordiaEventPayload ev;
            ev.kind = "lictor.active_repo.changed";
            ev.payload = Json::object({{"active", active_cwd},
                                       {"previous", json_opt_string(previous)},
                                       {"repos", json_string_array(canonical)}});
            client->event(sid, ev);
        } catch (...) {
            // best-effort
        }
    }

    const RepoStat stat = gather_repo_stat(active_cwd);
    if (active_changed) apply_auto_title(ctx, stat);

    if (stat.branch && stat.branch != ctx.task_state.branch) {
        try {
            RelayTaskOptions o;
            o.client = client.get();
            o.session_id = sid;
            o.injector = ctx.injector.get();
            o.state = ctx.task_state;
            o.branch = std::optional<std::string>(*stat.branch);
            o.source = "auto";
            ctx.task_state = relay_task(o);
            apply_auto_title(ctx, stat);
        } catch (const std::exception& e) {
            warn(std::string("pollLiveState branch relay best-effort failed: ") + e.what());
        }
    }

    if (ctx.injector && ctx.pending_stat_instructions) {
        try {
            refresh_pending_tasks_skill(*client, sid, *ctx.injector, *ctx.pending_stat_instructions);
        } catch (...) {
        }
    }

    if (ctx.injector) {
        try {
            const ConflictState cs = refresh_conflict_state(*client, sid, *ctx.injector, active_cwd, stat.branch);
            const bool changed = cs.title_mark != ctx.conflict_state.title_mark;
            ctx.conflict_state = cs;
            if (changed) apply_auto_title(ctx, stat);
        } catch (...) {
        }
    }
}

}  // namespace lictor
