// Domain: session-artifact-relay
#pragma once
// src/send-file-hook.ts: PostToolUse (SendUserFile) -> /v1/internal/send-file.
#include "lictor/hook_post.hpp"

namespace lictor {

inline constexpr std::size_t kSendFileMaxStdin = 64 * 1024;

std::optional<HookPost> plan_send_file_hook(std::string_view stdin_bytes, std::optional<double> port);
int run_send_file_hook();

}  // namespace lictor
