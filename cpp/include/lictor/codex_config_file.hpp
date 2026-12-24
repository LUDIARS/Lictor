// Domain: codex-runtime-bridge
#pragma once
// src/codex-config-file.ts
#include <optional>
#include <string>

#include "lictor/process.hpp"

namespace lictor {

// <CODEX_HOME or ~/.codex>/config.toml text; nullopt when missing/unreadable.
std::optional<std::string> read_codex_config_text(const proc::Env& env);

}  // namespace lictor
