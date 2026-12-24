// Domain: session-coordination
#pragma once
// src/chat-input.ts: `lictor cli chat <channel> <text...> | --text-file <path>`.
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

struct ChatText {
    std::optional<std::string> text;
    std::optional<std::string> error;  // invalid_arguments | file_read_failed | invalid_utf8 | empty_text
};
struct ChatInput {
    std::string channel;
    std::string text;
    std::optional<std::string> error;
};

// Strict UTF-8; remove one leading BOM and preserve all remaining characters.
ChatText decode_chat_text(const std::string& bytes);
ChatInput resolve_chat_input(std::span<const std::string> args);
bool is_strict_utf8(const std::string& bytes);

}  // namespace lictor
