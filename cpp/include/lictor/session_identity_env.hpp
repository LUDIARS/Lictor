// Domain: session-coordination
#pragma once
// src/session-identity-env.ts (C-5)
#include <array>
#include <optional>
#include <string>

#include "lictor/process.hpp"

namespace lictor {

inline constexpr std::array<const char*, 2> kSessionIdentityEnvKeys = {"LICTOR_SESSION_ID", "CONCORDIA_SESSION_ID"};

proc::Env pin_session_identity_env(const proc::Env& env, const std::optional<std::string>& session_id);

}  // namespace lictor
