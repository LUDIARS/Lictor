// Domain: bridge-attach
#pragma once
// Hooks that work on files instead of the sidecar:
//   src/session-id-hook.ts      SessionStart: write claude-session / claude-transcript state
//   src/attach/deliver-hook.ts  PostToolUse / UserPromptSubmit / SessionStart / Stop:
//                               hand the bridge mailbox (inbox/) to the model
// Both always exit 0. Paths follow node:path as Node picks it (win32 on
// Windows, posix elsewhere), and all strings are UTF-8 (see platform.hpp).
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lictor {

using EnvLookup = std::function<std::optional<std::string>(const char*)>;
EnvLookup process_env();

// src/session-state-authority.ts decodeSessionStateDirArgument.
std::optional<std::string> decode_state_dir_argument(const std::vector<std::string>& args);
// src/active-repos.ts resolveActiveReposDir.
std::string resolve_active_repos_dir(const EnvLookup& env, const std::string& cwd);
// src/session-id-hook.ts recordSessionIdHookPayload (errors are swallowed by the caller).
void record_session_id_payload(const std::string& raw, const std::vector<std::string>& args, const EnvLookup& env,
                               const std::string& cwd);

// src/attach/attach-registry.ts resolveAttachDir (null when no workspace root).
std::optional<std::string> resolve_attach_dir(const EnvLookup& env, const std::string& cwd, const std::string& home);
// src/attach/deliver-hook.ts handleDeliverHook: the stdout line (without "\n"), if any.
std::optional<std::string> handle_deliver_hook(const std::string& event, const std::string& raw, const EnvLookup& env,
                                               const std::string& cwd, const std::string& home);

int run_session_id_hook(const std::vector<std::string>& args);
int run_deliver_hook(const std::vector<std::string>& args);

}  // namespace lictor
