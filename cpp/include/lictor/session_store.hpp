// Domain: session-coordination
#pragma once
// src/session-store.ts: prepare this launch's session dir and decide whether claude may use it.
#include <memory>
#include <optional>
#include <string>

#include "lictor/session_dir.hpp"
#include "lictor/skill_injector.hpp"

namespace lictor {

inline constexpr const char* kSessionDirUnavailableKind = "lictor.session_dir.unavailable";

// SessionRootUnavailableReason names plus "session-dir-create-failed" / "workspace-untrusted".
using SessionDirProblem = std::string;

struct SessionStore {
    std::shared_ptr<SkillInjector> injector;  // null without a session dir
    bool add_session_dir = false;
    std::optional<SessionDirProblem> problem;
};

struct OpenSessionStoreInput : ResolveSessionRootInput {
    std::string session_id;
    SkillStrategy strategy = SkillStrategy::ClaudeAddDir;
    std::optional<std::string> claude_json_path;
};

SessionStore open_session_store(const OpenSessionStoreInput& input);

}  // namespace lictor
