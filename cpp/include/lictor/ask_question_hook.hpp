// Domain: ask-marker-relay
#pragma once
// src/ask-question-hook.ts: PreToolUse (AskUserQuestion) -> /v1/internal/ask-question.
// Denies the tool only when the sidecar says the picker is disabled for this session.
#include "lictor/hook_post.hpp"

namespace lictor {

std::optional<HookPost> plan_ask_question_hook(std::string_view stdin_bytes, std::optional<double> port);
// readDisabledFlag / buildAskQuestionDenyDecision.
bool read_disabled_flag(std::string_view response_body);
std::string ask_question_deny_decision();
int run_ask_question_hook();

}  // namespace lictor
