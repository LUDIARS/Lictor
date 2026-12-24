// Domain: session-coordination
#pragma once
// src/session-state-authority.ts: --state-dir-b64 <base64url> argument for session-id-hook.
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

std::string encode_session_state_dir_argument(const std::string& state_dir);
std::optional<std::string> decode_session_state_dir_argument(std::span<const std::string> args);

}  // namespace lictor
