// Domain: bridge-attach
#pragma once
// src/attach/deliver-hook.ts — PostToolUse / UserPromptSubmit / SessionStart / Stop:
// hand the bridge mailbox (inbox/) to the model. Works on files only (no sidecar)
// and always exits 0.
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor::attach {

// The stdout line (without "\n"), if any.
std::optional<std::string> handle_deliver_hook(const std::string& event, const std::string& raw, const proc::Env& env,
                                               const std::string& cwd,
                                               const std::optional<std::string>& home = std::nullopt);
int run_deliver_hook(std::span<const std::string> args);

}  // namespace lictor::attach
