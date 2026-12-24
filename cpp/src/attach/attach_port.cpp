// Domain: bridge-attach
// src/attach/attach-port.ts
#include "lictor/attach/attach_port.hpp"

#include "lictor/attach/attach_registry.hpp"
#include "lictor/jsutil.hpp"

namespace lictor::attach {

std::optional<std::string> resolve_sidecar_port(const SidecarPortInput& input) {
    auto env_trim = [&](const char* key) -> std::string {
        const auto it = input.env.find(key);
        return it == input.env.end() ? "" : str::trim(it->second);
    };
    const std::string direct = env_trim("LICTOR_PORT");
    if (!direct.empty()) return direct;
    std::string sid = input.claude_session_id ? str::trim(*input.claude_session_id) : "";
    if (sid.empty()) sid = env_trim("CLAUDE_CODE_SESSION_ID");
    if (sid.empty()) return std::nullopt;
    const auto dir = resolve_attach_dir({input.env, input.cwd, input.home});
    if (!dir) return std::nullopt;
    const auto record = read_live_attach_record(*dir, sid);
    if (!record) return std::nullopt;
    return std::to_string(record->port);
}

}  // namespace lictor::attach
