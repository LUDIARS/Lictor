// Domain: session-coordination
#pragma once
// src/sidecar.ts: the per-session loopback HTTP sidecar on top of Portus.
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lictor/concordia.hpp"
#include "lictor/conflict_watcher.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/meta.hpp"
#include "lictor/pending_stat_instructions.hpp"
#include "lictor/permission_audit.hpp"
#include "lictor/permission_pending.hpp"
#include "lictor/permission_runtime.hpp"
#include "lictor/provider.hpp"
#include "lictor/session_collaboration.hpp"
#include "lictor/session_shutdown.hpp"
#include "lictor/skill_injector.hpp"
#include "lictor/task_relay.hpp"
#include "lictor/text.hpp"

namespace lictor {

inline constexpr std::size_t kMaxBodyBytes = 64 * 1024;

struct ActiveRepoState {
    std::optional<std::string> last_active;
    std::vector<std::string> last_list;
};

struct RepinResult {
    bool ok = false;
    std::optional<std::string> path;
};

// Shared, mutable session state. Touch it only while holding the js lock.
struct SidecarContext {
    Meta meta;
    TitleState title_state;
    std::shared_ptr<ConcordiaClient> concordia;  // null: Concordia disabled / not registered
    std::optional<std::string> session_id;
    std::optional<std::string> role_label;
    std::shared_ptr<SkillInjector> injector;
    std::shared_ptr<PendingStatInstructions> pending_stat_instructions;
    // Raw writes to the wrapped CLI's pty. Empty: no pty (503 paths). Callers sanitize first.
    PtyWrite pty_writer;
    NotifyState notify_state;
    ConflictState conflict_state;
    TaskState task_state;
    std::shared_ptr<PermissionNotifications> notification_permissions;
    std::shared_ptr<PermissionPendingBuffer> permission_pending;
    std::shared_ptr<PermissionAuditWriter> permission_audit;
    bool ask_user_question_disabled = false;
    ActiveRepoState active_repo_state;
    std::function<std::optional<std::string>()> get_claude_session_id;  // empty = null
    std::function<Json(int limit, bool raw)> get_transcript;            // empty = null
    std::function<RepinResult()> repin_transcript;                      // empty = null
    std::function<void()> force_exit;                                   // empty = null
    std::function<void(bool immediate)> request_graceful_exit;          // empty = null
    std::shared_ptr<SessionShutdown> shutdown;
    std::shared_ptr<SessionCollaboration> collaboration;
};

class Sidecar {
public:
    int port = 0;
    void close();
    ~Sidecar();

    struct Impl;
    std::shared_ptr<Impl> impl;
};

// Binds 127.0.0.1:0. Throws when the bind fails.
std::shared_ptr<Sidecar> start_sidecar(std::shared_ptr<SidecarContext> ctx);

// Same rule as sidecar.ts: only 127.0.0.1 / ::1 / ::ffff:127.0.0.1.
bool is_loopback_peer(const std::string& remote_addr);

std::optional<std::string> resolve_discord_channel_id(const SidecarContext& ctx, const std::string& channel);
// sanitize_rename_arg / sanitize_slash_cmd / sanitize_key_seq live in text.hpp.
// Throws std::invalid_argument("choice must be an integer in [1, 50]").
std::string build_answer_sequence(double choice, bool escape_first = false);

}  // namespace lictor
