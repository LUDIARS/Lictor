// Domain: ask-marker-relay
#pragma once
// src/ask-question-relay.ts — detect AskUserQuestion / ExitPlanMode tool_use in
// Claude's transcript JSONL and relay them to Concordia's pending-question API.
// Concordia question ids are JS numbers, kept as double.
#include <optional>
#include <string>
#include <vector>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/provider.hpp"

namespace lictor {

struct QuestionOption {
    std::string label;
    std::optional<std::string> description;
    // { label, description? }
    Json to_json() const;
};

struct PendingQuestion {
    std::string id;  // AskUserQuestion tool_use id ("" when absent)
    std::string question;
    std::vector<QuestionOption> options;
    std::optional<bool> multi_select;  // undefined = single choice
};

std::vector<PendingQuestion> detect_ask_user_question(const std::string& line);
std::vector<PendingQuestion> detect_exit_plan_mode(const std::string& line);
std::vector<std::string> detect_answered_question_ids(const std::string& line);
// tool_input.questions[] (PreToolUse hook) -> PendingQuestion[] with id "".
std::vector<PendingQuestion> extract_pending_questions(const Json& questions);
// Normalize options ({label, description} or bare strings).
std::vector<QuestionOption> extract_options(const Json& raw);

// POST /v1/sessions/:id/pending-question. Concordia's question_id, nullopt on
// any failure. Never throws. Blocking (await).
std::optional<double> post_pending_question(const std::string& base_url, const std::string& session_id,
                                            const PendingQuestion& pq, const http::Headers& auth_headers = {});

// Answer payload accepted by POST /v1/sessions/:id/answer-question. Exactly one
// of answer_index / answer_indices / other_text is set.
struct AnswerQuestionBody {
    double question_id = 0;
    std::optional<double> answer_index;
    std::optional<std::vector<double>> answer_indices;
    std::optional<std::string> other_text;
    // { question_id, answer_index | answer_indices | other_text }
    Json to_json() const;
};

// true when Concordia accepted; false on refusal / outage. Never throws.
bool post_answer_question(const std::string& base_url, const std::string& session_id, const AnswerQuestionBody& body,
                          const http::Headers& auth_headers = {});
// Best-effort; never throws.
void post_resolve_question(const std::string& base_url, const std::string& session_id, double question_id,
                           const http::Headers& auth_headers = {});

bool provider_supports_ask_user_question(const ProviderConfig& provider);

}  // namespace lictor
