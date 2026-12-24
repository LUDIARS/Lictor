// Domain: permission-governance
// src/permission-answer.ts
#include "lictor/permission_answer.hpp"

namespace lictor {

namespace {
const char* const kEnter = "\r";
const char* const kEscape = "\x1b";
}  // namespace

std::optional<std::string> to_permission_answer(const Json& decision) {
    if (decision.is_string() && (decision.as_string() == "allow" || decision.as_string() == "deny")) {
        return decision.as_string();
    }
    // "ask" は「人間が TUI で決める」 の意味。 注入しない。
    return std::nullopt;
}

std::string build_permission_answer_sequence(const std::string& answer) {
    if (answer == "allow") return kEnter;
    return kEscape;  // deny
}

}  // namespace lictor
