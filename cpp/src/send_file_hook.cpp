// Domain: session-artifact-relay
// src/send-file-hook.ts
#include "lictor/send_file_hook.hpp"

#include "lictor/send_file_relay.hpp"

namespace lictor {

std::optional<HookPost> plan_send_file_hook(std::string_view stdin_bytes, std::optional<double> port) {
    if (stdin_bytes.size() > kSendFileMaxStdin) return std::nullopt;
    const auto input = js::parse(stdin_bytes);
    if (!input) return std::nullopt;
    auto relay = extract_send_file_relay(*input);
    const auto p = valid_hook_port(port);
    if (!relay || !p) return std::nullopt;
    return HookPost{"/v1/internal/send-file", std::move(*relay), 15000, *p};
}

int run_send_file_hook() { return run_hook_post(plan_send_file_hook, kSendFileMaxStdin); }

}  // namespace lictor
