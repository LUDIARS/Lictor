// Domain: context-injection
#pragma once
// src/pending-tasks.ts
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/pending_stat_instructions.hpp"
#include "lictor/skill_injector.hpp"

namespace lictor {

// -1 on network error (skill left alone), else the number of tasks.
int refresh_pending_tasks_skill(ConcordiaClient& client, const std::string& session_id, SkillInjector& injector,
                                PendingStatInstructions& instructions);
std::string render_task_payload(const Json& task, PendingStatInstructions& instructions);

}  // namespace lictor
