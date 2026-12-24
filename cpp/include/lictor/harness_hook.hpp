// Domain: context-injection
#pragma once
// src/harness-hook.ts: the --settings hook config Lictor hands to claude.
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct HookCommand {
    std::string type = "command";
    std::string command;
    int timeout = 0;
    Json to_json() const;  // { type, command, timeout }
};
struct HookMatcher {
    std::optional<std::string> matcher;  // omitted for SessionStart / Notification
    std::vector<HookCommand> hooks;
    Json to_json() const;  // { matcher?, hooks }
};
struct LictorHookSettings {
    std::vector<HookMatcher> pre_tool_use;
    std::vector<HookMatcher> post_tool_use;
    std::vector<HookMatcher> session_start;
    std::vector<HookMatcher> notification;
    // { hooks: { PreToolUse, PostToolUse, SessionStart, Notification } }
    Json to_json() const;
};

// NATIVE_HOOKS
const std::set<std::string>& native_hooks();

// Walk up from cwd looking for .claude/hooks/harness-guard.mjs.
std::optional<std::string> resolve_harness_guard(const std::string& cwd);

LictorHookSettings build_lictor_hook_settings(const std::optional<std::string>& harness_guard,
                                              const std::string& session_state_dir,
                                              const std::string& lictor_command = "lictor",
                                              const std::optional<std::string>& native_hook_command = std::nullopt);

}  // namespace lictor
