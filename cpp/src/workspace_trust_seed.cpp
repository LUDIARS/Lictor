// Domain: session-coordination
// src/workspace-trust-seed.ts
#include "lictor/workspace_trust_seed.hpp"

#include <algorithm>
#include <set>

#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

bool should_seed_workspace_trust(const WorkspaceTrustSeedEligibility& opts) {
    return opts.has_registered_concordia_session && opts.has_spawn_credential && opts.provider_name == "claude";
}

std::vector<std::string> collect_mcp_server_names(const std::string& cwd, const ClaudeJsonFs& fs) {
    std::set<std::string> names;
    std::string current = np::resolve(platform::current_dir(), {cwd});
    for (int depth = 0; depth < 64; depth += 1) {
        const std::string candidate = np::join({current, ".mcp.json"});
        if (fs.exists(candidate)) {
            try {
                const auto parsed = js::parse(fs.read_file(candidate));
                const Json* servers = parsed && parsed->is_object() ? parsed->find("mcpServers") : nullptr;
                if (servers && servers->is_object()) {
                    for (const auto& [name, _] : servers->members()) names.insert(name);
                }
            } catch (...) {
                // 壊れた .mcp.json は claude 側も無視する。
            }
        }
        const std::string parent = np::dirname(current);
        if (parent == current) break;
        current = parent;
    }
    return {names.begin(), names.end()};
}

std::optional<WorkspaceTrustSeedResult> seed_workspace_trust(const SeedWorkspaceTrustOptions& opts) {
    const ClaudeJsonFs& fs = opts.fs ? *opts.fs : default_claude_json_fs();
    const std::string claude_json_path = opts.claude_json_path ? *opts.claude_json_path : resolve_claude_json_path();
    auto doc = load_claude_json(claude_json_path, fs);
    if (!doc) return std::nullopt;
    Json& projects = doc->projects;

    const std::string normalized = normalize_project_key(opts.cwd);
    const std::string project_key = find_project_key(projects, normalized).value_or(normalized);
    if (!is_writable_entry(projects.find(project_key))) return std::nullopt;
    Json entry = projects.find(project_key) ? *projects.find(project_key) : Json::object();

    const Json* enabled_raw = entry.find("enabledMcpjsonServers");
    const Json* disabled_raw = entry.find("disabledMcpjsonServers");
    if ((enabled_raw && !enabled_raw->is_array()) || (disabled_raw && !disabled_raw->is_array())) return std::nullopt;
    const auto all_strings = [](const Json* arr) {
        if (!arr) return true;
        for (const auto& v : arr->items())
            if (!v.is_string()) return false;
        return true;
    };
    if (!all_strings(enabled_raw) || !all_strings(disabled_raw)) return std::nullopt;

    bool changed = false;
    const Json* accepted = entry.find("hasTrustDialogAccepted");
    if (!(accepted && accepted->is_bool() && accepted->as_bool())) {
        entry.set("hasTrustDialogAccepted", true);
        changed = true;
    }

    // new Set(...) keeps first-insertion order.
    std::vector<std::string> disabled;
    std::set<std::string> disabled_set, enabled_set;
    if (disabled_raw)
        for (const auto& v : disabled_raw->items())
            if (disabled_set.insert(v.as_string()).second) disabled.push_back(v.as_string());
    if (enabled_raw)
        for (const auto& v : enabled_raw->items()) enabled_set.insert(v.as_string());
    std::vector<std::string> disabled_servers;
    for (const auto& name : collect_mcp_server_names(opts.cwd, fs)) {
        if (disabled_set.count(name) || enabled_set.count(name)) continue;
        disabled_set.insert(name);
        disabled.push_back(name);
        disabled_servers.push_back(name);
        changed = true;
    }
    if (!disabled_servers.empty()) {
        Json arr = Json::array();
        for (const auto& n : disabled) arr.push_back(n);
        entry.set("disabledMcpjsonServers", std::move(arr));
    }
    projects.set(project_key, std::move(entry));

    if (changed) save_claude_json(claude_json_path, *doc, fs);
    return WorkspaceTrustSeedResult{true, checked_narrow<int>(disabled_servers.size())};
}

}  // namespace lictor
