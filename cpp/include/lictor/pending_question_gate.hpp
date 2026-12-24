// Domain: ask-marker-relay
#pragma once
// src/pending-question-gate.ts — hold pty injects while a question is open.
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace lictor {

struct DeferredInject {
    std::string text;  // already sanitized
};

// "all" (picker: any input commits) | "automatic" (ask marker: human input passes)
using HoldPolicy = std::string;

struct InjectHoldOrigin {
    bool bypasses_marker_hold = false;
};

// marker:<questionId>
std::string marker_gate_id(long long question_id);

class PendingQuestionGate {
public:
    explicit PendingQuestionGate(std::function<void(const std::string&)> flush,
                                 std::function<void(const std::string&)> log = {});
    bool is_open() const { return !open_.empty(); }
    std::size_t deferred_count() const { return queue_.size(); }
    void open_question(const std::string& id, const HoldPolicy& policy = "all");
    void resolve_question(const std::string& id);
    // true = held (the caller must not write to the pty).
    bool should_defer(const std::string& text, InjectHoldOrigin origin = {});
    void force_clear();

private:
    bool holds_inject(InjectHoldOrigin origin) const;
    void flush_queue();
    void log(const std::string& msg) const {
        if (log_) log_(msg);
    }

    std::function<void(const std::string&)> flush_;
    std::function<void(const std::string&)> log_;
    std::vector<std::pair<std::string, HoldPolicy>> open_;  // Map (insertion order)
    std::vector<DeferredInject> queue_;
};

}  // namespace lictor
