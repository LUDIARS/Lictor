// Domain: permission-governance
// src/permission-hook.ts
#include "lictor/permission_hook.hpp"

namespace lictor {

std::optional<HookPost> plan_permission_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = js::parse(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const Json* tool = input->find("tool_name");
    const auto p = valid_hook_port(port);
    if (!tool || !tool->is_string() || !p) return std::nullopt;
    Json body = Json::object();
    copy_if_present(body, *input, "tool_name");
    copy_if_present(body, *input, "tool_input");
    copy_if_present(body, *input, "permission_mode");
    copy_if_present(body, *input, "tool_use_id");
    copy_if_present(body, *input, "guard_result");
    return HookPost{"/v1/internal/permission-check", std::move(body), 3000, *p};
}

int run_permission_hook() { return run_hook_post(plan_permission_hook); }

}  // namespace lictor
