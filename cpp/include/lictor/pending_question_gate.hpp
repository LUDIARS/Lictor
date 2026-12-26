// Domain: ask-marker-relay
#pragma once
// src/pending-question-gate.ts — hold pty injects while a question is open.
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lictor {

// "all" (picker: any input commits) | "automatic" (ask marker: human input passes) |
// "permission" (a permission dialog: a bare Enter answers it and passes, any text waits)
using HoldPolicy = std::string;

struct InjectHoldOrigin {
    bool bypasses_marker_hold = false;
    std::optional<std::string> source = std::nullopt;
};

struct DeferredInject {
    std::string text;  // already sanitized
    InjectHoldOrigin origin;
};

// Texts held while a permission is asked for. Beyond it the oldest is dropped and reported.
inline constexpr std::size_t kMaxPermissionHeld = 50;

// A held text that was never written.
struct InjectHoldDrop {
    std::string reason;  // "hold_queue_full" | "session_ending"
    std::optional<std::string> source;
    std::size_t chars = 0;  // UTF-16 length
};

// marker:<questionId>
std::string marker_gate_id(long long question_id);

class PendingQuestionGate {
public:
    explicit PendingQuestionGate(std::function<void(const std::string&)> flush,
                                 std::function<void(const std::string&)> log = {},
                                 std::function<void(const InjectHoldDrop&)> on_drop = {});
    bool is_open() const { return !open_.empty(); }
    bool permission_open() const { return has("permission"); }
    std::size_t deferred_count() const { return queue_.size(); }
    void open_question(const std::string& id, const HoldPolicy& policy = "all");
    void resolve_question(const std::string& id);
    // true = held (the caller must not write to the pty).
    bool should_defer(const std::string& text, InjectHoldOrigin origin = {});
    // Drops what is held; each text is reported.
    void force_clear();

private:
    bool has(std::string_view policy) const;
    bool holds_inject(const InjectHoldOrigin& origin) const;
    void drop(const char* reason, const DeferredInject& item) const;
    void flush_queue();
    void log(const std::string& msg) const {
        if (log_) log_(msg);
    }

    std::function<void(const std::string&)> flush_;
    std::function<void(const std::string&)> log_;
    std::function<void(const InjectHoldDrop&)> on_drop_;
    std::vector<std::pair<std::string, HoldPolicy>> open_;  // Map (insertion order)
    std::vector<DeferredInject> queue_;
};

}  // namespace lictor
