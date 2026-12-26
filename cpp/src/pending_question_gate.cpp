// Domain: ask-marker-relay
// src/pending-question-gate.ts
#include "lictor/pending_question_gate.hpp"

#include <algorithm>
#include <iterator>

#include "lictor/jsutil.hpp"

namespace lictor {

std::string marker_gate_id(long long question_id) { return "marker:" + std::to_string(question_id); }

PendingQuestionGate::PendingQuestionGate(std::function<void(const std::string&)> flush,
                                         std::function<void(const std::string&)> log,
                                         std::function<void(const InjectHoldDrop&)> on_drop)
    : flush_(std::move(flush)), log_(std::move(log)), on_drop_(std::move(on_drop)) {}

void PendingQuestionGate::open_question(const std::string& id, const HoldPolicy& policy) {
    if (id.empty()) return;
    if (std::any_of(open_.begin(), open_.end(), [&](const auto& e) { return e.first == id; })) return;
    open_.emplace_back(id, policy);
    log("pending-question-gate: opened (id=" + id + ", policy=" + policy + ", open=" + std::to_string(open_.size()) + ")");
}

void PendingQuestionGate::resolve_question(const std::string& id) {
    if (id.empty()) return;
    const auto it = std::find_if(open_.begin(), open_.end(), [&](const auto& e) { return e.first == id; });
    if (it == open_.end()) return;
    open_.erase(it);
    log("pending-question-gate: resolved (id=" + id + ", open=" + std::to_string(open_.size()) + ")");
    flush_queue();
}

bool PendingQuestionGate::should_defer(const std::string& text, InjectHoldOrigin origin) {
    // 本文が CR/LF だけの inject = 「Enter キーを押す」 という制御信号。 marker 質問では通す。
    const bool is_bare_enter =
        !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c == '\r' || c == '\n'; });
    // 先に保留した本文が残っているときは Enter も並ばせる。
    // 許可の画面では、 Enter だけの inject が答えになる。 止めた文があっても並ばせない。
    if (is_bare_enter && permission_open() && !has("all")) return false;
    const bool enter_bypasses = is_bare_enter && queue_.empty();
    if (!holds_inject({.bypasses_marker_hold = origin.bypasses_marker_hold || enter_bypasses})) return false;
    if (permission_open() && queue_.size() >= kMaxPermissionHeld) {
        drop("hold_queue_full", queue_.front());
        queue_.erase(queue_.begin());
    }
    queue_.push_back({text, origin});
    log(std::string("pending-question-gate: deferred inject (bypass=") + (origin.bypasses_marker_hold ? "true" : "false") +
        ", queued=" + std::to_string(queue_.size()) + ")");
    return true;
}

bool PendingQuestionGate::has(std::string_view policy) const {
    return std::any_of(open_.begin(), open_.end(), [&](const auto& e) { return e.second == policy; });
}

void PendingQuestionGate::drop(const char* reason, const DeferredInject& item) const {
    if (on_drop_) on_drop_({reason, item.origin.source, str::utf16_length(item.text)});
}

bool PendingQuestionGate::holds_inject(const InjectHoldOrigin& origin) const {
    for (const auto& [id, policy] : open_) {
        if (policy != "automatic") return true;
        if (!origin.bypasses_marker_hold) return true;
    }
    return false;
}

void PendingQuestionGate::force_clear() {
    if (open_.empty() && queue_.empty()) return;
    log("pending-question-gate: force-clear (dropped open=" + std::to_string(open_.size()) +
        ", queued=" + std::to_string(queue_.size()) + ")");
    open_.clear();
    std::vector<DeferredInject> dropped;
    dropped.swap(queue_);
    for (const auto& item : dropped) drop("session_ending", item);
}

void PendingQuestionGate::flush_queue() {
    // Take them out first so a flush() that re-enters can't double-send.
    const auto ready = std::stable_partition(queue_.begin(), queue_.end(), [this](const DeferredInject& item) { return holds_inject(item.origin); });
    std::vector<DeferredInject> pending(std::make_move_iterator(ready), std::make_move_iterator(queue_.end()));
    queue_.erase(ready, queue_.end());
    if (pending.empty()) return;
    log("pending-question-gate: flushing " + std::to_string(pending.size()) + " held inject(s)");
    for (const auto& item : pending) flush_(item.text);
}

}  // namespace lictor
