// Domain: bridge-attach
#pragma once
// src/attach/attach-delivery.ts: mailbox items -> claude hook output (pure).
#include <optional>
#include <string>

#include "lictor/attach/attach_mailbox.hpp"

namespace lictor::attach {

// "PostToolUse" | "UserPromptSubmit" | "SessionStart" | "Stop"
bool is_delivery_event(const std::string& value);
std::optional<std::string> render_inbox_text(const MailDrain& drain);
std::optional<Json> build_delivery_output(const std::string& event, const MailDrain& drain);

}  // namespace lictor::attach
