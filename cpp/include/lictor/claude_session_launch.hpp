// Domain: session-coordination
#pragma once
// src/claude-session-launch.ts
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/claude_json.hpp"
#include "lictor/harness_hook.hpp"

namespace lictor {

inline constexpr const char* kSessionSettingsFilename = "lictor-hook-settings.json";

bool is_workspace_trusted(const std::string& workspace_root, const std::string& claude_json_path,
                          const ClaudeJsonFs& fs = default_claude_json_fs());
bool is_workspace_trusted(const std::string& workspace_root);  // resolve_claude_json_path()

struct ClaudeSessionLaunchInput {
    std::string session_dir;
    bool add_session_dir = false;
    std::vector<std::string> user_args;
    std::function<LictorHookSettings()> hooks;  // empty = null
};

struct ClaudeSessionLaunch {
    std::vector<std::string> args;
    bool hooks_wired = false;
    std::optional<std::string> settings_error;
};

ClaudeSessionLaunch prepare_claude_session_launch(const ClaudeSessionLaunchInput& input);

}  // namespace lictor
