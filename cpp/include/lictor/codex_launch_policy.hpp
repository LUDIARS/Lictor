// Domain: codex-runtime-bridge
#pragma once
// src/codex-launch-policy.ts
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

// "read-only" | "workspace-write" | "danger-full-access" (kept as the string).
using CodexSandboxMode = std::string;

inline constexpr const char* kCodexSandboxEnv = "LICTOR_CODEX_SANDBOX";

// nullopt when unset; throws std::runtime_error on an invalid value.
std::optional<CodexSandboxMode> codex_sandbox_from_env(const proc::Env& env);
std::vector<std::string> codex_sandbox_args(const std::optional<CodexSandboxMode>& sandbox);
bool config_declares_node_repl(const std::optional<std::string>& config_text);
std::vector<std::string> node_repl_disable_args(const std::optional<CodexSandboxMode>& sandbox, bool node_repl_declared);
std::vector<std::string> codex_app_server_config_args(std::span<const std::string> provider_args);

}  // namespace lictor
