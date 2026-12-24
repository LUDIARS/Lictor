// Domain: context-injection
// src/harness-hook.ts
#include "lictor/harness_hook.hpp"

#include "lictor/node_path.hpp"
#include "lictor/session_state_authority.hpp"

namespace lictor {

namespace np = node_path::native;

Json HookCommand::to_json() const {
    Json o = Json::object();
    o.set("type", type);
    o.set("command", command);
    o.set("timeout", timeout);
    return o;
}

Json HookMatcher::to_json() const {
    Json o = Json::object();
    if (matcher) o.set("matcher", *matcher);
    Json arr = Json::array();
    for (const auto& h : hooks) arr.push_back(h.to_json());
    o.set("hooks", std::move(arr));
    return o;
}

Json LictorHookSettings::to_json() const {
    const auto list = [](const std::vector<HookMatcher>& v) {
        Json arr = Json::array();
        for (const auto& m : v) arr.push_back(m.to_json());
        return arr;
    };
    Json hooks = Json::object();
    hooks.set("PreToolUse", list(pre_tool_use));
    hooks.set("PostToolUse", list(post_tool_use));
    hooks.set("SessionStart", list(session_start));
    hooks.set("Notification", list(notification));
    Json o = Json::object();
    o.set("hooks", std::move(hooks));
    return o;
}

const std::set<std::string>& native_hooks() {
    static const std::set<std::string> s = {"permission-hook", "ask-question-hook", "notification-hook",
                                            "send-file-hook", "session-id-hook"};
    return s;
}

std::optional<std::string> resolve_harness_guard(const std::string& cwd) {
    const std::string guard_rel = np::join({".claude", "hooks", "harness-guard.mjs"});
    std::string dir = cwd;
    while (!dir.empty()) {
        const std::string cand = np::join({dir, guard_rel});
        if (fsx::exists(cand)) return cand;
        const std::string parent = np::dirname(dir);
        if (parent == dir) break;
        dir = parent;
    }
    return std::nullopt;
}

LictorHookSettings build_lictor_hook_settings(const std::optional<std::string>& harness_guard,
                                              const std::string& session_state_dir, const std::string& lictor_command,
                                              const std::optional<std::string>& native_hook_command) {
    const auto cli = [&](const std::string& args) {
        const std::string name = args.substr(0, args.find(' '));
        const bool native = native_hook_command && !native_hook_command->empty() && native_hooks().count(name) > 0;
        const std::string& prefix = native ? *native_hook_command : lictor_command;
        return prefix + " cli " + args;
    };
    LictorHookSettings s;
    s.pre_tool_use.push_back({"Bash|Edit|Write|MultiEdit|NotebookEdit|Read|Glob|Grep|mcp__.*",
                              {{"command", cli("permission-hook"), 610}}});
    s.pre_tool_use.push_back({"AskUserQuestion", {{"command", cli("ask-question-hook"), 10}}});
    if (harness_guard && !harness_guard->empty()) {
        std::string path = *harness_guard;
        for (char& c : path)
            if (c == '\\') c = '/';
        s.pre_tool_use.push_back({"Bash", {{"command", "node \"" + path + "\"", 10}}});
    }
    s.post_tool_use.push_back({"SendUserFile", {{"command", cli("send-file-hook"), 30}}});
    s.session_start.push_back(
        {std::nullopt,
         {{"command", cli("session-id-hook " + encode_session_state_dir_argument(session_state_dir)), 10}}});
    s.notification.push_back({std::nullopt, {{"command", cli("notification-hook"), 10}}});
    return s;
}

}  // namespace lictor
