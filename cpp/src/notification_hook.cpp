// Domain: permission-governance
// src/notification-hook.ts
#include "lictor/notification_hook.hpp"

namespace lictor {

std::optional<HookPost> plan_notification_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = js::parse(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const auto p = valid_hook_port(port);
    if (!p) return std::nullopt;
    Json body = Json::object();
    copy_if_present(body, *input, "message");
    copy_if_present(body, *input, "cwd");
    copy_if_present(body, *input, "session_id", "claude_session_id");
    return HookPost{"/v1/internal/notification", std::move(body), 3000, *p};
}

int run_notification_hook() { return run_hook_post(plan_notification_hook); }

}  // namespace lictor
