// Domain: session-coordination
// src/task-set-repo.ts
#include "lictor/task_set_repo.hpp"

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

namespace {

bool same_payload(const TaskSetPayload& a, const TaskSetPayload& b) {
    return a.repo == b.repo && a.branch == b.branch && a.desc == b.desc;
}

TaskSetRepoResult resolve_raw(const TaskSetPayload& payload, const CheckoutProbe& probe) {
    if (!payload.repo) return {true, payload, {}};
    const std::string& repo = *payload.repo;
    if (!probe.is_directory(repo)) return {false, {}, "lictor cli task set: --repo '" + repo + "' does not exist"};
    const auto current = probe.current_branch(repo);
    if (!current) return {false, {}, "lictor cli task set: --repo '" + repo + "' is not a git checkout"};
    if (payload.branch && !payload.branch->empty()) return {true, payload, {}};
    if (current->empty() || *current == "HEAD") {
        return {false, {}, "lictor cli task set: --repo '" + repo + "' has no current branch (detached HEAD); pass --branch"};
    }
    TaskSetPayload filled = payload;
    filled.branch = *current;
    return {true, filled, {}};
}

// src/contracts/task-set-repo.contract.ts (post). Fixed diagnostics only: never include paths.
contract::Verdict task_set_repo_post(const TaskSetRepoResult& result, const TaskSetPayload& payload,
                                     const CheckoutProbe& probe) {
    if (!payload.repo) return result.ok && same_payload(result.payload, payload) ? contract::Verdict{} : "non-repo payload changed";
    if (!probe.is_directory(*payload.repo)) return result.ok ? contract::Verdict("missing repo accepted") : contract::Verdict{};
    const auto current = probe.current_branch(*payload.repo);
    if (!current) return result.ok ? contract::Verdict("non-checkout accepted") : contract::Verdict{};
    std::optional<std::string> expected;
    if (payload.branch && !payload.branch->empty()) expected = payload.branch;
    else if (!current->empty() && *current != "HEAD") expected = current;
    if (!expected) return result.ok ? contract::Verdict("detached checkout accepted without branch") : contract::Verdict{};
    return result.ok && result.payload.branch == expected && result.payload.repo == payload.repo
               ? contract::Verdict{}
               : "branch fill mismatch";
}

}  // namespace

TaskSetRepoResult resolve_task_set_repo(const TaskSetPayload& payload, const CheckoutProbe& probe) {
    return contract::observe<TaskSetRepoResult>(
        {"C-4", "599076b6", "src/task-set-repo.ts:17"}, {}, [&] { return resolve_raw(payload, probe); },
        [&](const TaskSetRepoResult& result) { return task_set_repo_post(result, payload, probe); });
}

const CheckoutProbe& git_checkout_probe() {
    static const CheckoutProbe probe{
        [](const std::string& path) {
            try {
                return fsx::exists(path) && fsx::is_dir(path);
            } catch (...) {
                return false;
            }
        },
        [](const std::string& path) -> std::optional<std::string> {
            try {
                const std::string inside =
                    str::trim(proc::run_checked("git", {"-C", path, "rev-parse", "--is-inside-work-tree"}));
                if (inside != "true") return std::nullopt;
                return str::trim(proc::run_checked("git", {"-C", path, "rev-parse", "--abbrev-ref", "HEAD"}));
            } catch (...) {
                return std::nullopt;
            }
        }};
    return probe;
}

}  // namespace lictor
