// Domain: bridge-attach
#pragma once
// src/attach/attach-port.ts: this session's sidecar port (LICTOR_PORT, else
// the bridge attach registration file).
#include <optional>
#include <string>

#include "lictor/process.hpp"

namespace lictor::attach {

struct SidecarPortInput {
    proc::Env env;
    std::string cwd;
    std::optional<std::string> claude_session_id;  // hook input session_id; else env CLAUDE_CODE_SESSION_ID
    std::optional<std::string> home;
};

std::optional<std::string> resolve_sidecar_port(const SidecarPortInput& input);

}  // namespace lictor::attach
