// Domain: context-injection
#pragma once
// src/event-reactor.ts (+ TitleState from src/sidecar.ts)
#include <functional>
#include <optional>
#include <string>

#include "lictor/auto_title.hpp"
#include "lictor/handled_events.hpp"
#include "lictor/inject_report.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/meta.hpp"

namespace lictor {

struct TitleState {
    std::optional<std::string> manual_override;
};

struct NotifyState {
    std::optional<std::string> mark;        // e.g. "[!]"
    std::optional<std::string> expires_at;  // ISO; nullopt = persistent
    Json to_json() const;
};

NotifyState new_notify_state();
bool is_notify_stale(const NotifyState& state);

struct AnswerQuestion {
    double question_id = 0;
    double index = -1;
    std::string text;
};

struct TaskCompletion {
    std::optional<double> pr_number;
    std::string outcome;
};

struct ReactorContext {
    Meta* meta = nullptr;
    TitleState* title_state = nullptr;
    NotifyState* notify_state = nullptr;
    std::function<std::optional<std::string>()> conflict_mark;
    std::function<void()> refresh_auto_title;
    std::optional<std::string> own_session_id;
    std::function<void()> on_pending_task_hint;
    std::function<void(const std::string& text, const std::optional<std::string>& source)> on_inject;  // optional
    std::function<void(const AnswerQuestion&)> on_answer_question;                                     // optional
    std::function<void(const TaskCompletion&)> on_task_completion;                                     // optional
    // optional: the answer to a permission this session asked for; decision is "allow" or "deny"
    std::function<void(const std::string& request_id, const std::string& decision)> on_answer_permission;
    HandledEvents* handled = nullptr;                // optional: what this session has already acted on
    std::function<void(const InjectDrop&)> on_drop;  // optional: an event left out because of `handled`
    std::function<void()> on_stop;  // optional: whoever launched this session asks it to end
};

void react_to_event(const Json& ev, ReactorContext& ctx);

struct TitleMarks {
    std::optional<std::string> conflict;
    std::optional<std::string> notify;
};
std::string compose_title_with(const AutoTitleOptions& base_inputs, const TitleMarks& marks);
void apply_title_with_marks(const TitleState& title_state, const AutoTitleOptions& base_inputs, const TitleMarks& marks);

}  // namespace lictor
