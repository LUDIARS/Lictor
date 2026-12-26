// Domain: session-coordination
#pragma once
// SidecarContext of src/sidecar.ts: the session state that the sidecar, the
// Concordia reactors and the live-state poller share. Apart from sidecar.hpp so
// that those do not depend on the HTTP server.
#include <functional>
#include <memory>
#include <optional>
#include <string>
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

namespace lictor {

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
    std::optional<std::string> excubitor_url;  // empty: from the environment
    std::shared_ptr<SkillInjector> injector;
    std::shared_ptr<PendingStatInstructions> pending_stat_instructions;
    // Raw writes to the wrapped CLI's pty. Empty: no pty (503 paths). Callers sanitize first.
    PtyWrite pty_writer;
    NotifyState notify_state;
    ConflictState conflict_state;
    TaskState task_state;
    std::shared_ptr<PermissionNotifications> notification_permissions;
    std::shared_ptr<PermissionHold> permission_hold;  // unset when no pty is wrapped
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

}  // namespace lictor
