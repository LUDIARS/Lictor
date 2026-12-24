// Domain: session-coordination
// src/session-store.ts
#include "lictor/session_store.hpp"

#include "lictor/claude_session_launch.hpp"

namespace lictor {

SessionStore open_session_store(const OpenSessionStoreInput& input) {
    const auto without = [](const SessionDirProblem& problem) {
        SessionStore s;
        s.problem = problem;
        return s;
    };
    const auto root = resolve_session_root(input);
    if (!root.ok) return without(session_root_unavailable_reason_name(root.reason));
    std::shared_ptr<SkillInjector> injector;
    try {
        prepare_sessions_root(root.sessions_root);
        injector = std::make_shared<SkillInjector>(input.session_id, input.strategy,
                                                   SkillInjectorOptions{root.sessions_root});
    } catch (...) {
        return without("session-dir-create-failed");
    }
    const bool trusted = input.claude_json_path ? is_workspace_trusted(root.workspace_root, *input.claude_json_path)
                                                : is_workspace_trusted(root.workspace_root);
    SessionStore s;
    s.injector = std::move(injector);
    s.add_session_dir = trusted;
    if (!trusted) s.problem = "workspace-untrusted";
    return s;
}

}  // namespace lictor
