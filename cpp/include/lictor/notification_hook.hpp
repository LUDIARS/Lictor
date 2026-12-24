// Domain: permission-governance
#pragma once
// src/notification-hook.ts: Notification -> /v1/internal/notification.
#include "lictor/hook_post.hpp"

namespace lictor {

std::optional<HookPost> plan_notification_hook(std::string_view stdin_bytes, std::optional<double> port);
int run_notification_hook();

}  // namespace lictor
