// Domain: session-coordination
// src/claude-json.ts
#include "lictor/claude_json.hpp"

#include <stdexcept>

#include "lictor/js_json.hpp"
#include "lictor/meta.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

const ClaudeJsonFs& default_claude_json_fs() {
    static const ClaudeJsonFs fs{
        [](const std::string& p) { return fsx::exists(p); },
        [](const std::string& p) -> std::string {
            auto t = fsx::read_text(p);
            if (!t) throw std::runtime_error("ENOENT: no such file or directory, open '" + p + "'");
            return *t;
        },
        [](const std::string& p, const std::string& data) { fsx::write_text(p, data); },
    };
    return fs;
}

std::string resolve_claude_json_path(const proc::Env& env) {
    const auto it = env.find("CLAUDE_CONFIG_DIR");
    const std::string config_dir = it != env.end() ? str::trim(it->second) : "";
    return !config_dir.empty() ? np::join({config_dir, ".claude.json"}) : np::join({platform::home_dir(), ".claude.json"});
}
std::string resolve_claude_json_path() { return resolve_claude_json_path(proc::current_env()); }

std::string normalize_project_key(const std::string& path) {
    return str::replace_all(np::resolve(platform::current_dir(), {path}), "\\", "/");
}

std::string comparable_project_key(const std::string& key, const std::string& platform) {
    const std::string slashed = str::replace_all(key, "\\", "/");
    return platform == "win32" ? node_path::win32::js_to_lower(slashed) : slashed;
}
std::string comparable_project_key(const std::string& key) { return comparable_project_key(key, node_platform()); }

std::optional<std::string> find_project_key(const Json& projects, const std::string& normalized_key) {
    const std::string target = comparable_project_key(normalized_key);
    for (const auto& [key, _] : projects.members())
        if (comparable_project_key(key) == target) return key;
    return std::nullopt;
}

bool is_writable_entry(const Json* entry) { return entry == nullptr || entry->is_object(); }

std::optional<ClaudeJsonDoc> load_claude_json(const std::string& path, const ClaudeJsonFs& fs) {
    if (!fs.exists(path)) return std::nullopt;
    std::optional<Json> root;
    try {
        root = js::parse(fs.read_file(path));
    } catch (...) {
        return std::nullopt;
    }
    if (!root || !root->is_object()) return std::nullopt;
    const Json* projects = root->find("projects");
    if (projects && !projects->is_object()) return std::nullopt;
    ClaudeJsonDoc doc;
    if (!projects) root->set("projects", Json::object());
    doc.projects = root->at("projects");
    doc.root = std::move(*root);
    return doc;
}

void save_claude_json(const std::string& path, ClaudeJsonDoc& doc, const ClaudeJsonFs& fs) {
    doc.root.set("projects", doc.projects);
    fs.write_file(path, js_stringify(doc.root));
}

}  // namespace lictor
