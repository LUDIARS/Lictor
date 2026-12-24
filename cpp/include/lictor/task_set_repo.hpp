// Domain: session-coordination
#pragma once
// src/task-set-repo.ts — `lictor cli task set --repo` checkout check (CLI side).
#include <functional>
#include <optional>
#include <string>

#include "lictor/task_set_args.hpp"

namespace lictor {

struct CheckoutProbe {
    std::function<bool(const std::string& path)> is_directory;
    // Current branch ("HEAD" when detached), nullopt when not a git checkout.
    std::function<std::optional<std::string>(const std::string& path)> current_branch;
};

struct TaskSetRepoResult {
    bool ok = false;
    TaskSetPayload payload;  // when ok
    std::string error;       // when !ok
};

// Contract C-4 (observe).
TaskSetRepoResult resolve_task_set_repo(const TaskSetPayload& payload, const CheckoutProbe& probe);
// isDirectory via the fs, currentBranch via `git -C <path> rev-parse ...`.
const CheckoutProbe& git_checkout_probe();

}  // namespace lictor
