// Domain: local-agent
#pragma once
// src/local-agent/hooks.ts: lifecycle hooks (subset of the Claude Code hook
// contract). Every error is swallowed.
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lictor::local_agent {

// "SessionStart" | "UserPromptSubmit" | "Stop"
struct HookEntry {
    std::string command;
    std::optional<double> timeout_ms;
};
using HookMap = std::map<std::string, std::vector<HookEntry>>;

HookMap load_hooks(const std::string& path);

struct HookContext {
    std::string session_id;
    std::string cwd;
    std::optional<std::string> prompt;  // UserPromptSubmit only
};

// Runs the event's hooks in order; their trimmed stdout joined by "\n".
std::string run_hooks(const std::string& event, const HookContext& ctx, const HookMap& hooks);

}  // namespace lictor::local_agent
