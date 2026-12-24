// Domain: permission-governance
#pragma once
// src/permission-hook.ts: PreToolUse -> /v1/internal/permission-check (observation only).
#include "lictor/hook_post.hpp"

namespace lictor {

std::optional<HookPost> plan_permission_hook(std::string_view stdin_bytes, std::optional<double> port);
int run_permission_hook();

}  // namespace lictor
