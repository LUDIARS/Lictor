// Domain: ask-marker-relay
#pragma once
// src/ask-marker.ts — the ```ask text protocol (steering prompts, detection,
// fallback rendering).
#include <optional>
#include <string>
#include <vector>

#include "lictor/ask_question_relay.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

struct AskMarker {
    std::string question;
    bool multi_select = false;
    std::vector<QuestionOption> options;
    // JSON.stringify shape: { question, multiSelect, options }
    Json to_json() const;
};

// ```ask\n<json with ` escaped as `>\n```
std::string render_ask_marker_fallback(const AskMarker& marker);

extern const char* const ASK_MARKER_COMMON;
extern const char* const ASK_MARKER_CLAUDE_ADDENDUM;
extern const char* const ASK_MARKER_CLAUDE_ADDENDUM_INTERACTIVE;
extern const char* const ASK_MARKER_SKILL_NAME;
extern const char* const ASK_MARKER_SKILL_DESCRIPTION;
extern const char* const ASK_MARKER_SKILL_BODY;
// ASK_MARKER_COMMON + ASK_MARKER_CLAUDE_ADDENDUM
std::string ask_marker_claude_system_prompt();

std::string claude_ask_marker_system_prompt(bool ask_user_question_disabled);
// Writes <sessionDir>/ask-marker-system-prompt.txt and returns its path. Throws on write failure.
std::string write_ask_marker_prompt(const std::string& session_dir, bool ask_user_question_disabled = true);

std::optional<AskMarker> detect_ask_marker(const std::string& line);
std::optional<AskMarker> parse_ask_marker_text(const std::string& text);

}  // namespace lictor
