// Domain: session-coordination
#pragma once
// src/spawn-context.ts
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

inline constexpr const char* kConcordiaSpawnIdEnv = "CONCORDIA_SPAWN_ID";
inline constexpr const char* kConcordiaSpawnCwdModeEnv = "CONCORDIA_SPAWN_CWD_MODE";

// {} or { concordia_spawn_id, concordia_spawn_cwd_mode } (Json object).
Json concordia_spawn_session_metadata(const proc::Env& env);
Json concordia_spawn_session_metadata();  // process.env

}  // namespace lictor
