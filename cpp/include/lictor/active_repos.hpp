// Domain: session-coordination
#pragma once
// src/active-repos.ts
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

std::string resolve_active_repos_dir(const proc::Env& env);
std::string resolve_active_repos_dir();  // process.env
std::string active_repos_path(const std::string& state_dir, const std::string& claude_session_id);
std::string claude_session_state_path(const std::string& state_dir, const std::string& lictor_session_id);
std::optional<std::string> read_claude_session_id(const std::string& path);
std::string claude_transcript_state_path(const std::string& state_dir, const std::string& lictor_session_id);
std::optional<std::string> read_claude_transcript_path(const std::string& path);
std::vector<std::string> read_active_repos(const std::string& file_path);

using GitCommonDirReader = std::function<std::optional<std::string>(const std::string& repo_path)>;
// Cached checkout -> repository root resolver.
std::function<std::string(const std::string&)> create_active_repo_root_resolver(GitCommonDirReader read_common_dir = {});
std::vector<std::string> resolve_active_repo_roots(std::span<const std::string> repos);
std::string pick_active_repo(std::span<const std::string> repos, const std::string& fallback);

}  // namespace lictor
