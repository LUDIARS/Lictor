// Domain: session-coordination
#pragma once
// src/sidecar.ts: the per-session loopback HTTP sidecar on top of Portus.
#include <memory>
#include <optional>
#include <string>

#include "lictor/permission_runtime.hpp"
#include "lictor/sidecar_context.hpp"
#include "lictor/text.hpp"

namespace lictor {

inline constexpr std::size_t kMaxBodyBytes = 64 * 1024;

class Sidecar {
public:
    int port = 0;
    void close();
    // Same as POST /v1/internal/permission-response, for an answer that came as an event. The js lock is
    // held by the caller. A request takes one answer; any later one is not handled.
    AnswerOutcome answer_permission(const std::string& request_id, const std::string& decision);
    ~Sidecar();

    struct Impl;
    std::shared_ptr<Impl> impl;
};

// Binds 127.0.0.1:0. Throws when the bind fails.
std::shared_ptr<Sidecar> start_sidecar(std::shared_ptr<SidecarContext> ctx);

// Same rule as sidecar.ts: only 127.0.0.1 / ::1 / ::ffff:127.0.0.1.
bool is_loopback_peer(const std::string& remote_addr);

// src/request-guard.ts: the refusal code for a request that did not come from a program on this PC,
// nullopt when it may pass. Only a browser sends Origin and no page calls the sidecar, so any value
// is refused. Host must be a loopback name.
std::optional<std::string> request_refusal(const std::optional<std::string>& origin,
                                           const std::optional<std::string>& host);

std::optional<std::string> resolve_discord_channel_id(const SidecarContext& ctx, const std::string& channel);
// sanitize_rename_arg / sanitize_slash_cmd / sanitize_key_seq live in text.hpp.
// Throws std::invalid_argument("choice must be an integer in [1, 50]").
std::string build_answer_sequence(double choice, bool escape_first = false);

}  // namespace lictor
