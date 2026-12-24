// Domain: ask-marker-relay
// src/ask-question-hook.ts
#include "lictor/ask_question_hook.hpp"

#include "lictor/platform.hpp"

namespace lictor {

std::optional<HookPost> plan_ask_question_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = js::parse(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const Json* tool = input->find("tool_name");
    const auto p = valid_hook_port(port);
    if (!tool || !tool->is_string() || tool->as_string() != "AskUserQuestion" || !p) return std::nullopt;
    const Json* tool_input = input->find("tool_input");
    if (!tool_input || !tool_input->is_object()) return std::nullopt;
    const Json* questions = tool_input->find("questions");
    if (!questions || !questions->is_array() || questions->items().empty()) return std::nullopt;
    return HookPost{"/v1/internal/ask-question", Json::object({{"questions", *questions}}), 4000, *p};
}

bool read_disabled_flag(std::string_view response_body) {
    const auto parsed = js::parse(response_body);
    if (!parsed || !parsed->is_object()) return false;
    const Json* flag = parsed->find("ask_user_question_disabled");
    return flag && flag->is_bool() && flag->as_bool();
}

std::string ask_question_deny_decision() {
    return Json::object(
               {{"hookSpecificOutput",
                 Json::object(
                     {{"hookEventName", "PreToolUse"},
                      {"permissionDecision", "deny"},
                      {"permissionDecisionReason",
                       "このセッションでは AskUserQuestion の対話 picker は使えません "
                       "(Lictor のリレー越しには回答できないため)。"
                       "あなたの質問は Lictor が既に Concordia 経由でユーザへ送信済みです。"
                       "同じ内容を ask マーカーで聞き直さないでください。"
                       "回答は通常のユーザメッセージとして届くので、ここでターンを終えて待ってください。"}})}})
        .dump();
}

int run_ask_question_hook() {
    return run_hook_post(plan_ask_question_hook, kHookMaxStdin, [](const std::string& body) {
        if (read_disabled_flag(body)) platform::write_stdout(ask_question_deny_decision());
    });
}

}  // namespace lictor
