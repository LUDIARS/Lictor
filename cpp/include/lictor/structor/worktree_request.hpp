// Domain: structor-worktree
#pragma once
// src/structor/worktree-request.ts (+ worktree-cli-args.ts)
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor::structor {

struct WorktreeRequest {
    std::string op;  // add | remove | prune | link-deps | branch-remove
    std::string repo, path, branch, worktree;
    Json to_json() const;
};
struct WorktreeParse {
    bool ok = false;
    WorktreeRequest value;
    std::string error;
};
inline constexpr std::size_t kPathMaxChars = 1024;
bool is_worktree_op_name(const Json& value);
WorktreeParse parse_worktree_request(const Json& body);
std::vector<std::string> structor_args(const WorktreeRequest& request);
// src/structor/worktree-cli-args.ts
std::optional<WorktreeRequest> build_worktree_cli_request(std::span<const std::string> args, const std::string& cwd);

}  // namespace lictor::structor
