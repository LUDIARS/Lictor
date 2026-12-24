// Domain: context-injection
#pragma once
// src/conflict-watcher.ts
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/skill_injector.hpp"

namespace lictor {

struct ConflictState {
    int count = 0;
    std::optional<std::string> title_mark;  // e.g. "⚠2"; nullopt when clear
    Json to_json() const;  // {count, titleMark}
};

ConflictState refresh_conflict_state(ConcordiaClient& client, const std::string& session_id, SkillInjector& injector,
                                     const std::string& repo, const std::optional<std::string>& branch);

}  // namespace lictor
