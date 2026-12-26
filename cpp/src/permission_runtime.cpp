// Domain: permission-governance
// src/permission-runtime.ts
#include "lictor/permission_runtime.hpp"

#include "lictor/active_repos.hpp"
#include "lictor/permission_answer.hpp"
#include "lictor/permission_evasion.hpp"
#include "lictor/permission_log.hpp"
#include "lictor/permission_notify.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {
constexpr std::int64_t kNotificationResponseTtlMs = 600'000;
}  // namespace

PermissionRuntime::PermissionRuntime(PermissionHost host, PermissionRuntimeOptions options) : host_(std::move(host)) {
    now_ = options.now ? std::move(options.now) : std::function<std::int64_t()>([] { return rt::now_ms(); });
    pending = options.pending ? std::move(options.pending)
                              : std::make_shared<PermissionPendingBuffer>(PendingBufferOptions{{}, {}, now_});
    notifications = options.notifications ? std::move(options.notifications)
                                          : std::make_shared<PermissionNotifications>();
    audit_ = options.audit ? std::move(options.audit)
                           : std::make_shared<PermissionAuditWriter>(create_permission_audit_writer(resolve_active_repos_dir()));
    load_layers_ = options.load_layers ? std::move(options.load_layers)
                                       : [](const std::string& cwd) { return load_permission_layers(cwd); };
    defer_post_ = std::move(options.defer_post);
}

// settings 層は 1 セッション中は変わらない前提で 1 度だけ読む。
const std::vector<PermissionRuleLayer>& PermissionRuntime::rule_layers() {
    if (!layers_) {
        try {
            layers_ = load_layers_(host_.cwd());
        } catch (...) {
            layers_ = std::vector<PermissionRuleLayer>{};
        }
    }
    return *layers_;
}

void PermissionRuntime::record(const PermissionObservation& observation, const std::string& outcome,
                               const std::optional<std::string>& message, const std::optional<std::string>& decision) {
    const Json* command = nullptr;
    if (observation.tool_input && observation.tool_input->is_object()) command = observation.tool_input->find("command");
    std::vector<std::string> evasion;
    if (command) {
        for (const auto& flag : detect_evasion(*command)) evasion.push_back(flag.code);
    }
    PermissionAuditEntry entry;
    entry.ts = rt::iso_from_ms(now_());
    entry.session_id = host_.session_id();
    entry.cwd = host_.cwd();
    entry.tool = observation.tool_name;
    entry.summary = summarize_tool_input(observation.tool_name, observation.tool_input);
    entry.permission_mode = observation.permission_mode;
    entry.outcome = outcome;
    entry.request_id = observation.request_id;
    entry.rule = match_permission_rule(rule_layers(), observation.tool_name, observation.tool_input);
    entry.evasion = std::move(evasion);
    entry.message = message;
    entry.decision = decision;
    audit_->write(entry);
}

CheckOutcome PermissionRuntime::observe_check(const CheckPayload& payload) {
    const std::string request_id = str::uuid();
    PermissionObservation observation;
    observation.request_id = request_id;
    observation.tool_name = payload.tool_name;
    observation.tool_input = payload.tool_input;
    if (payload.permission_mode && payload.permission_mode->is_string()) {
        observation.permission_mode = payload.permission_mode->as_string();
    }
    if (payload.tool_use_id && payload.tool_use_id->is_string() && !payload.tool_use_id->as_string().empty()) {
        observation.tool_use_id = payload.tool_use_id->as_string();
    }
    observation.at = now_();

    pending->record(observation, observation.at);
    // ここではまだ結末が判らない。人間に聞かれたなら同じ request_id で
    // `prompted` が追記され、監査レポートがこの候補を自動許可の集計から除外する。
    record(observation, "auto-allowed");
    write_permission_log({"deferred", request_id, payload.tool_name, 0, std::nullopt});
    return {request_id, true};
}

NotificationOutcome PermissionRuntime::handle_notification(const Json& message) {
    const NotificationClassification classified = classify_notification(message);
    const std::string text = message.is_string() ? message.as_string() : "";

    if (classified.kind == "idle") {
        if (const auto held = hold()) held->note_idle();
    }
    if (classified.kind != "permission") {
        if (classified.kind == "unknown" && !text.empty()) {
            // 文言変更を沈黙で握りつぶさない。
            record({str::uuid(), classified.tool_name.value_or("unknown"), Json(), std::nullopt, now_()},
                   "notification-unknown", text);
        }
        return {classified.kind, false, std::nullopt, false};
    }

    const std::optional<PermissionObservation> matched = pending->take(classified.tool_name);
    const PermissionObservation observation =
        matched ? *matched
                : PermissionObservation{str::uuid(), classified.tool_name.value_or("unknown"), Json(), std::nullopt, now_()};

    // カードを出せなくても、 画面は開いている。
    if (const auto held = hold()) held->asked(observation.request_id, observation.tool_use_id);

    const PermissionRequestFn concordia = host_.concordia ? host_.concordia() : PermissionRequestFn{};
    const std::optional<std::string> session_id = host_.session_id();
    if (!concordia || !session_id || session_id->empty()) {
        record(observation, matched ? "prompted" : "notification-unmatched", text);
        return {"permission", matched.has_value(), observation.request_id, false};
    }

    // A notification card has no hook-held request that can time out on its
    // own. Keep its lifetime bounded so a late remote response cannot send a
    // key to a dialog the user has already handled (or to the normal TUI).
    PermissionObservation notification = observation;
    notification.at = now_();
    (*notifications)[notification.request_id] = notification;
    const std::string outcome = matched ? "prompted" : "notification-unmatched";
    bool posted = true;
    if (defer_post_) {
        defer_post_([this, concordia, sid = *session_id, notification, outcome, text] {
            post_card(concordia, sid, notification, outcome, text);
        });
    } else {
        posted = post_card(concordia, *session_id, notification, outcome, text);
    }
    return {"permission", matched.has_value(), observation.request_id, posted};
}

bool PermissionRuntime::post_card(const PermissionRequestFn& concordia, const std::string& session_id,
                                  const PermissionObservation& observation, const std::string& outcome,
                                  const std::string& text) {
    try {
        Json payload = Json::object({{"request_id", observation.request_id}, {"tool_name", observation.tool_name}});
        if (observation.tool_input) payload.set("tool_input", *observation.tool_input);
        concordia(session_id, payload);
    } catch (...) {
        notifications->erase(observation.request_id);
        record(observation, "post-failed", text);
        write_permission_log({"post-failed", observation.request_id, observation.tool_name, 0,
                              std::string("permission notification failed")});
        return false;
    }
    record(observation, outcome, text);
    write_permission_log({"posted-immediately", observation.request_id, observation.tool_name, 0, std::nullopt});
    return true;
}

AnswerOutcome PermissionRuntime::answer(const std::string& request_id, const Json& decision) {
    const auto it = notifications->find(request_id);
    if (it == notifications->end()) return {false, std::nullopt};
    const PermissionObservation observation = it->second;
    if (now_() - observation.at >= kNotificationResponseTtlMs) {
        notifications->erase(request_id);
        return {false, std::nullopt};
    }
    const std::optional<std::string> answer = to_permission_answer(decision);
    if (!answer) {
        // "ask" = 人間が TUI で決める。 待ち行列からは外すが打鍵はしない。
        notifications->erase(request_id);
        return {true, std::nullopt};
    }
    const auto writer = host_.pty_writer ? host_.pty_writer() : std::function<void(std::string_view)>{};
    if (!writer) {
        notifications->erase(request_id);
        return {true, std::string("pty not available — cannot answer the dialog")};
    }
    notifications->erase(request_id);
    // Fixed key sequence only (never the remote input itself).
    writer(build_permission_answer_sequence(*answer));
    if (const auto held = hold()) held->answered_request(request_id);
    record(observation, "answered-remote", std::nullopt, *answer);
    write_permission_log({"answered", request_id, observation.tool_name, 0, std::nullopt});
    return {true, std::nullopt};
}

// 停止時に待ち行列を捨てる (再開後の誤注入を防ぐ)。
void PermissionRuntime::dispose() {
    notifications->clear();
    pending->clear();
}

}  // namespace lictor
