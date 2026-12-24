// Domain: session-coordination
#pragma once
// src/task-relay.ts
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/skill_injector.hpp"

namespace lictor {

struct TaskState {
    std::optional<std::string> branch;
    std::optional<std::string> desc;
    std::optional<std::string> updated_at;
    Json to_json() const;  // {branch, desc, updatedAt}
};

TaskState new_task_state();

struct RelayTaskOptions {
    ConcordiaClient* client = nullptr;
    std::optional<std::string> session_id;
    SkillInjector* injector = nullptr;
    TaskState state;
    // outer nullopt = undefined (keep state), inner nullopt = null.
    std::optional<std::optional<std::string>> branch;
    std::optional<std::optional<std::string>> desc;
    std::string source;  // "auto" | "explicit"
};

TaskState relay_task(const RelayTaskOptions& opts);
void seed_task_protocol_skill(SkillInjector& injector);

}  // namespace lictor
