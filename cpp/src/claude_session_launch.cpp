// Domain: session-coordination
// src/claude-session-launch.ts
#include "lictor/claude_session_launch.hpp"

#include <exception>

#include "lictor/js_json.hpp"
#include "lictor/node_path.hpp"

namespace lictor {

bool is_workspace_trusted(const std::string& workspace_root, const std::string& claude_json_path,
                          const ClaudeJsonFs& fs) {
    try {
        const auto doc = load_claude_json(claude_json_path, fs);
        if (!doc) return false;
        const std::string wanted = comparable_project_key(normalize_project_key(workspace_root));
        for (const auto& [key, entry] : doc->projects.members()) {
            if (comparable_project_key(str::replace_all(key, "\\", "/")) != wanted) continue;
            const Json* accepted = entry.is_object() ? entry.find("hasTrustDialogAccepted") : nullptr;
            if (accepted && accepted->is_bool() && accepted->as_bool()) return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

bool is_workspace_trusted(const std::string& workspace_root) {
    return is_workspace_trusted(workspace_root, resolve_claude_json_path());
}

ClaudeSessionLaunch prepare_claude_session_launch(const ClaudeSessionLaunchInput& input) {
    ClaudeSessionLaunch out;
    if (input.add_session_dir) {
        out.args.push_back("--add-dir");
        out.args.push_back(input.session_dir);
    }
    out.args.insert(out.args.end(), input.user_args.begin(), input.user_args.end());
    if (!input.hooks) return out;
    try {
        const std::string path = node_path::native::join({input.session_dir, kSessionSettingsFilename});
        fsx::write_text(path, js_stringify(input.hooks().to_json(), 2));
        out.args.push_back("--settings");
        out.args.push_back(path);
        out.hooks_wired = true;
        return out;
    } catch (const std::exception& e) {
        out.settings_error = e.what();
        return out;
    }
}

}  // namespace lictor
