// Domain: session-coordination
#pragma once
// src/live-state.ts: periodic session state reflection (stat / active repo / branch / pending tasks / conflicts / title).
#include <string>

#include "lictor/sidecar_context.hpp"
#include "lictor/skill_injector.hpp"
#include "lictor/stat.hpp"

namespace lictor {

inline constexpr int kStatIntervalMs = 10 * 60 * 1000;
inline constexpr int kPollIntervalMs = 60 * 1000;

void apply_auto_title(SidecarContext& ctx, const RepoStat& stat);
void sync_session_context_skill(SkillInjector& injector, const std::string& cwd);
void push_stat(SidecarContext& ctx);
void poll_live_state(SidecarContext& ctx);

}  // namespace lictor
