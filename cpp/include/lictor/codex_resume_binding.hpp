// Domain: codex-runtime-bridge
#pragma once
// src/codex-resume-binding.ts
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

std::optional<std::string> explicit_codex_resume_thread_id(std::span<const std::string> args);
bool is_resume_relay_record(const std::string& line, double since_ms);

}  // namespace lictor
