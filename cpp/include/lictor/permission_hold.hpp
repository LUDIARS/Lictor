// Domain: permission-governance
#pragma once
// src/permission-hold.ts: Claude is asking for a permission, so text that arrives waits.
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/pending_question_gate.hpp"

namespace lictor {

// From the answer to the first text: the dialog closes and the input line comes back.
inline constexpr int kPermissionSettleMs = 500;

// Touch it only while holding the js lock.
class PermissionHold : public std::enable_shared_from_this<PermissionHold> {
public:
    using After = std::function<void(int ms, std::function<void()> run)>;

    // after: a timer whose callback holds the js lock. Unset: rt::set_timeout.
    explicit PermissionHold(std::shared_ptr<PendingQuestionGate> gate, After after = {});

    // Also true right after an answer, while the dialog closes.
    bool is_open() const { return !open_.empty() || !settling_.empty(); }
    // tool_use_id: nullopt for a Claude whose hooks do not pass it; any tool result ends it then.
    void asked(const std::string& request_id, std::optional<std::string> tool_use_id);
    // A key that answers whatever is on screen: the oldest request.
    void answered();
    void answered_request(const std::string& request_id);
    void note_tool_result(const std::string& tool_use_id);
    // Claude is back at its input line, so no dialog is left.
    void note_idle();
    // Only watches what the person types. Enter alone counts: a digit or Escape can belong to a note
    // being written in the dialog, so for those the tool result ends it.
    void note_local_keys(std::string_view keys);

private:
    struct Open {
        std::string request_id;
        std::optional<std::string> tool_use_id;
    };
    void settle(const std::string& request_id);
    template <class Which>
    void close(Which which);

    std::shared_ptr<PendingQuestionGate> gate_;
    After after_;
    std::vector<Open> open_;
    std::vector<std::string> settling_;
    std::deque<std::string> finished_;  // tools with a result, in case the notification comes after it
};

}  // namespace lictor
