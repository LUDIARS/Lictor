// Domain: ask-marker-relay
#pragma once
// src/answer-code.ts — leading option codes ([A], [A][C], [A, C]) in text answers.
#include <optional>
#include <string>
#include <vector>

#include "lictor/ask_marker.hpp"
#include "lictor/ask_question_relay.hpp"

namespace lictor {

std::vector<double> parse_option_codes(const std::string& text, double option_count);
std::optional<AnswerQuestionBody> build_text_answer_body(double question_id, const std::string& reply,
                                                         const AskMarker& marker);

}  // namespace lictor
