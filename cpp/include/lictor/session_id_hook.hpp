// Domain: session-coordination
#pragma once
// src/session-id-hook.ts — SessionStart: write the claude-session / claude-transcript
// state files. Works on files only (no sidecar) and always exits 0.
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

// recordSessionIdHookPayload (errors are swallowed by run_session_id_hook).
void record_session_id_payload(const std::string& raw, const std::vector<std::string>& args, const proc::Env& env);
int run_session_id_hook(const std::vector<std::string>& args);

}  // namespace lictor
