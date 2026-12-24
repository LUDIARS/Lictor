// Domain: session-coordination
#pragma once
// src/session-dir.ts: where the per-session folder lives (<workspace>/.lictor/sessions).
#include <array>
#include <string>

#include "lictor/process.hpp"

namespace lictor {

inline constexpr std::array<const char*, 4> kWorkspaceRootEnvKeys = {
    "LUDIARS_ROOT", "CONCORDIA_WORKSPACE_ROOT", "EXCUBITOR_ARS_ROOT", "ARS_ROOT"};

enum class SessionRootUnavailableReason {
    WorkspaceRootUnresolved,   // "workspace-root-unresolved"
    WorkspaceRootNotAbsolute,  // "workspace-root-not-absolute"
    WorkspaceRootMissing,      // "workspace-root-missing"
    WorkspaceRootInUserHome,   // "workspace-root-in-user-home"
};
const char* session_root_unavailable_reason_name(SessionRootUnavailableReason r);

struct SessionRootResolution {
    bool ok = false;
    std::string workspace_root;  // ok only
    std::string sessions_root;   // ok only
    SessionRootUnavailableReason reason = SessionRootUnavailableReason::WorkspaceRootUnresolved;  // !ok only
};

struct ResolveSessionRootInput {
    proc::Env env;
    std::string cwd;
    std::string home;
};

bool is_inside_directory(const std::string& path, const std::string& parent);
SessionRootResolution resolve_session_root(const ResolveSessionRootInput& input);
// Throws when the sessions dir cannot be created / .gitignore cannot be written.
void prepare_sessions_root(const std::string& sessions_root);

}  // namespace lictor
