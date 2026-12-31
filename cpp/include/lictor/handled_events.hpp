// Domain: context-injection
#pragma once
// What this session has already acted on, so that an event that arrives twice types once.
// Kept in memory only: a new start of Lictor registers a new session, and old events are not addressed to it.
#include <deque>
#include <map>
#include <optional>
#include <string>

namespace lictor {

class HandledEvents {
public:
    enum class Seen { first, repeated, conflicting };

    // conflicting: the id is known, but with another text or source.
    Seen inject(const std::string& delivery_id, const std::string& text, const std::optional<std::string>& source);
    // true the first time that question is answered.
    bool answer(double question_id);
    // The answer did not reach the terminal, so a repeat of it is still wanted.
    void forget_answer(double question_id);

    static constexpr std::size_t kRemembered = 1024;  // of each kind; the oldest goes first

private:
    std::map<std::string, std::string> injects_;  // delivery id -> digest of the content
    std::deque<std::string> inject_order_;
    std::deque<double> answers_;
};

}  // namespace lictor
