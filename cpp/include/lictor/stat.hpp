// Domain: transcript-observation
#pragma once
// src/stat.ts
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

struct LastCommit {
    std::string sha;
    std::string iso;
    std::string subject;
};

struct RepoStat {
    std::string repo_path;
    std::optional<std::string> branch;
    bool dirty = false;
    int staged_count = 0;
    int unstaged_count = 0;
    int untracked_count = 0;
    int unpushed_count = 0;
    std::optional<LastCommit> last_commit;
    std::optional<std::string> upstream;
    std::string gathered_at;
    Json to_json() const;
};

RepoStat gather_repo_stat(const std::string& cwd);

}  // namespace lictor
