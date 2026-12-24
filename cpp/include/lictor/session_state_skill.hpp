// Domain: session-coordination
#pragma once
// src/session-state-skill.ts
#include <optional>

#include "lictor/skill_injector.hpp"
#include "lictor/stat.hpp"

namespace lictor {

void write_session_state_skill(SkillInjector& injector, const std::optional<RepoStat>& stat);

}  // namespace lictor
