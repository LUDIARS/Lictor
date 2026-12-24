// Domain: session-coordination
#pragma once
// src/claude-json.ts: the shared door to ~/.claude.json (Claude Code settings).
#include <functional>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

// existsSync / readFileSync(utf8) / writeFileSync(utf8). read throws on failure.
struct ClaudeJsonFs {
    std::function<bool(const std::string&)> exists;
    std::function<std::string(const std::string&)> read_file;
    std::function<void(const std::string&, const std::string&)> write_file;
};
const ClaudeJsonFs& default_claude_json_fs();

// root is the parsed document (an object); projects is root.projects (an object).
// The TS keeps projects as an alias into root; here save_claude_json writes
// projects back into root (same key position) before serializing.
struct ClaudeJsonDoc {
    Json root;
    Json projects;
};

std::string resolve_claude_json_path(const proc::Env& env);
std::string resolve_claude_json_path();
std::string normalize_project_key(const std::string& path);
std::string comparable_project_key(const std::string& key, const std::string& platform);
std::string comparable_project_key(const std::string& key);  // process.platform
std::optional<std::string> find_project_key(const Json& projects, const std::string& normalized_key);
// entry === undefined (nullptr here) || plain object
bool is_writable_entry(const Json* entry);
std::optional<ClaudeJsonDoc> load_claude_json(const std::string& path, const ClaudeJsonFs& fs = default_claude_json_fs());
void save_claude_json(const std::string& path, ClaudeJsonDoc& doc, const ClaudeJsonFs& fs = default_claude_json_fs());

}  // namespace lictor
