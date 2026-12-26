// Domain: permission-governance
#pragma once
// src/permission-runtime.ts
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/permission_audit.hpp"
#include "lictor/permission_hold.hpp"
#include "lictor/permission_pending.hpp"
#include "lictor/permission_rules.hpp"

namespace lictor {

// concordia.permissionRequest(id, {request_id, tool_name, tool_input}); throws on failure.
using PermissionRequestFn = std::function<void(const std::string& session_id, const Json& payload)>;

// Live view of the sidecar context (the TS passes getters: Concordia and the
// pty writer are attached after the sidecar starts).
struct PermissionHost {
    std::function<std::optional<std::string>()> session_id;
    std::function<std::string()> cwd;
    // Empty function returned = ctx.concordia is null.
    std::function<PermissionRequestFn()> concordia;
    // Empty function returned = ctx.ptyWriter is null.
    std::function<std::function<void(std::string_view)>()> pty_writer;
    // Unset or null: nothing holds text back while a permission is asked for.
    std::function<std::shared_ptr<PermissionHold>()> hold = {};
};

using PermissionNotifications = std::map<std::string, PermissionObservation>;

struct PermissionRuntimeOptions {
    std::shared_ptr<PermissionPendingBuffer> pending;
    std::shared_ptr<PermissionAuditWriter> audit;
    std::shared_ptr<PermissionNotifications> notifications;
    std::function<std::vector<PermissionRuleLayer>(const std::string& cwd)> load_layers;
    std::function<std::int64_t()> now;
    // Runs the card's post after handle_notification has answered. Unset: posted before it answers.
    std::function<void(std::function<void()>)> defer_post;
};

struct CheckPayload {
    std::string tool_name;
    std::optional<Json> tool_input;       // nullopt = undefined
    std::optional<Json> permission_mode;  // only a string is used
    std::optional<Json> tool_use_id = std::nullopt;  // only a string is used
};

struct CheckOutcome {
    std::string request_id;
    bool deferred = true;
};

struct NotificationOutcome {
    std::string kind;  // "permission" | "idle" | "unknown"
    bool matched = false;
    std::optional<std::string> request_id;
    bool posted = false;
};

struct AnswerOutcome {
    bool handled = false;
    std::optional<std::string> error;
};

class PermissionRuntime {
public:
    explicit PermissionRuntime(PermissionHost host, PermissionRuntimeOptions options = {});

    std::shared_ptr<PermissionPendingBuffer> pending;
    std::shared_ptr<PermissionNotifications> notifications;

    // PreToolUse: record the observation and release the hook (never decides).
    CheckOutcome observe_check(const CheckPayload& payload);
    // Notification hook. With defer_post, `posted` says that a card is on its way; a failed post is in
    // the permission audit. Without it, blocks on the Concordia post (an `await`).
    NotificationOutcome handle_notification(const Json& message);
    // Remote answer to a notification card: keystrokes into the TUI.
    AnswerOutcome answer(const std::string& request_id, const Json& decision);
    void dispose();

private:
    const std::vector<PermissionRuleLayer>& rule_layers();
    // True once Concordia took the card. Drops the observation when it did not.
    bool post_card(const PermissionRequestFn& concordia, const std::string& session_id,
                   const PermissionObservation& observation, const std::string& outcome, const std::string& text);
    void record(const PermissionObservation& observation, const std::string& outcome,
                const std::optional<std::string>& message = std::nullopt,
                const std::optional<std::string>& decision = std::nullopt);

    std::shared_ptr<PermissionHold> hold() const { return host_.hold ? host_.hold() : nullptr; }

    PermissionHost host_;
    std::shared_ptr<PermissionAuditWriter> audit_;
    std::function<std::vector<PermissionRuleLayer>(const std::string&)> load_layers_;
    std::function<std::int64_t()> now_;
    std::function<void(std::function<void()>)> defer_post_;
    std::optional<std::vector<PermissionRuleLayer>> layers_;
};

}  // namespace lictor
