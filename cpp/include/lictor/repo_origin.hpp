// Domain: session-coordination
#pragma once
// src/repo-origin.ts
#include <functional>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

using RepoOriginReader = std::function<std::optional<std::string>(const std::string& cwd)>;

std::optional<std::string> read_repo_origin(const std::string& cwd, const RepoOriginReader& read_origin = {});
// { ...payload, repo_origin: readRepoOrigin(payload.repo_path) } for a Json object payload.
Json with_repo_origin(Json payload);

}  // namespace lictor
