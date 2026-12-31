// Domain: ask-marker-relay
// src/ask-question-relay.ts
#include "lictor/ask_question_relay.hpp"

#include "lictor/http.hpp"

namespace lictor {

namespace {

constexpr int POST_TIMEOUT_MS = 2000;
constexpr std::size_t EXIT_PLAN_MODE_PLAN_MAX_CHARS = 1500;
const char* const EXIT_PLAN_MODE_FALLBACK_PLAN = "(プラン本文なし)";
const char* const EXIT_PLAN_MODE_QUESTION_PREFIX = "プラン承認: このプランで進めますか?";

std::vector<QuestionOption> exit_plan_mode_options() {
    return {
        {"承認 (auto-accept edits)", std::nullopt},
        {"承認 (編集は手動確認)", std::nullopt},
        {"却下 (プラン継続)", std::nullopt},
    };
}

// obj?.[key] for a JSON value: only plain objects have properties here.
const Json* prop(const Json* obj, std::string_view key) {
    if (!obj || !obj->is_object()) return nullptr;
    return obj->find(key);
}

bool is_string(const Json* v) { return v && v->is_string(); }

// The content array of an assistant/user line of the given type, or nullptr.
const Json* message_content(const Json& msg, std::string_view type) {
    if (!msg.is_object()) return nullptr;
    const Json* t = msg.find("type");
    if (!t || !t->is_string() || t->as_string() != type) return nullptr;
    const Json* content = prop(prop(&msg, "message"), "content");
    if (!content || !content->is_array()) return nullptr;
    return content;
}

bool is_tool_use_named(const Json& part, std::string_view name) {
    if (!part.is_object()) return false;
    const Json* t = part.find("type");
    if (!is_string(t) || t->as_string() != "tool_use") return false;
    const Json* n = part.find("name");
    return is_string(n) && n->as_string() == name;
}

std::string session_url(const std::string& base_url, const std::string& session_id, const std::string& tail) {
    return base_url + "/v1/sessions/" + str::encode_uri_component(session_id) + tail;
}

}  // namespace

Json QuestionOption::to_json() const {
    Json o = Json::object();
    o.set("label", label);
    if (description) o.set("description", *description);
    return o;
}

std::vector<PendingQuestion> detect_ask_user_question(const std::string& line) {
    const auto msg = js::parse(line);
    if (!msg) return {};
    const Json* content = message_content(*msg, "assistant");
    if (!content) return {};
    std::vector<PendingQuestion> out;
    for (const Json& part : content->items()) {
        if (!is_tool_use_named(part, "AskUserQuestion")) continue;
        const Json* questions = prop(part.find("input"), "questions");
        if (!questions || !questions->is_array() || questions->items().empty()) continue;
        const Json* idv = part.find("id");
        const std::string id = is_string(idv) ? idv->as_string() : "";
        for (const Json& q : questions->items()) {
            if (!js::truthy(q)) continue;
            const Json* question = prop(&q, "question");
            if (!is_string(question) || str::trim(question->as_string()).empty()) continue;
            const Json* raw_options = prop(&q, "options");
            auto options = extract_options(raw_options ? *raw_options : Json());
            if (options.empty()) continue;
            out.push_back({id, question->as_string(), std::move(options), std::nullopt});
        }
    }
    return out;
}

std::vector<PendingQuestion> detect_exit_plan_mode(const std::string& line) {
    const auto msg = js::parse(line);
    if (!msg) return {};
    const Json* content = message_content(*msg, "assistant");
    if (!content) return {};
    std::vector<PendingQuestion> out;
    for (const Json& part : content->items()) {
        if (!is_tool_use_named(part, "ExitPlanMode")) continue;
        const Json* idv = part.find("id");
        const std::string id = is_string(idv) ? idv->as_string() : "";
        const Json* raw_plan = prop(part.find("input"), "plan");
        const std::string plan = is_string(raw_plan) ? str::slice_units(raw_plan->as_string(), EXIT_PLAN_MODE_PLAN_MAX_CHARS)
                                                     : std::string(EXIT_PLAN_MODE_FALLBACK_PLAN);
        out.push_back({id, std::string(EXIT_PLAN_MODE_QUESTION_PREFIX) + "\n\n" + plan, exit_plan_mode_options(),
                       std::nullopt});
    }
    return out;
}

std::vector<std::string> detect_answered_question_ids(const std::string& line) {
    const auto msg = js::parse(line);
    if (!msg) return {};
    const Json* content = message_content(*msg, "user");
    if (!content) return {};
    std::vector<std::string> out;
    for (const Json& part : content->items()) {
        if (!part.is_object()) continue;
        const Json* t = part.find("type");
        if (!is_string(t) || t->as_string() != "tool_result") continue;
        const Json* id = part.find("tool_use_id");
        if (is_string(id) && !id->as_string().empty()) out.push_back(id->as_string());
    }
    return out;
}

std::vector<PendingQuestion> extract_pending_questions(const Json& questions) {
    if (!questions.is_array()) return {};
    std::vector<PendingQuestion> out;
    for (const Json& q : questions.items()) {
        if (!q.is_object() && !q.is_array()) continue;
        const Json* question = prop(&q, "question");
        if (!is_string(question) || str::trim(question->as_string()).empty()) continue;
        const Json* raw_options = prop(&q, "options");
        auto options = extract_options(raw_options ? *raw_options : Json());
        if (options.empty()) continue;
        out.push_back({"", question->as_string(), std::move(options), std::nullopt});
    }
    return out;
}

std::vector<QuestionOption> extract_options(const Json& raw) {
    if (!raw.is_array()) return {};
    std::vector<QuestionOption> out;
    for (const Json& opt : raw.items()) {
        if (opt.is_string()) {
            std::string s = str::trim(opt.as_string());
            if (!s.empty()) out.push_back({std::move(s), std::nullopt});
            continue;
        }
        if (opt.is_object()) {
            const Json* label = opt.find("label");
            const Json* description = opt.find("description");
            if (is_string(label) && !str::trim(label->as_string()).empty()) {
                std::string normalized = str::trim(label->as_string());
                if (is_string(description) && !str::trim(description->as_string()).empty()) {
                    out.push_back({std::move(normalized), str::trim(description->as_string())});
                } else {
                    out.push_back({std::move(normalized), std::nullopt});
                }
            }
        }
    }
    return out;
}

std::optional<double> post_pending_question(const std::string& base_url, const std::string& session_id,
                                            const PendingQuestion& pq, const http::Headers& auth_headers) {
    try {
        const std::string url = session_url(base_url, session_id, "/pending-question");
        Json options = Json::array();
        for (const auto& o : pq.options) options.push_back(o.to_json());
        Json body = Json::object();
        body.set("question", pq.question);
        body.set("options", std::move(options));
        body.set("multi_select", pq.multi_select.value_or(false) == true);
        http::Request req;
        req.method = "POST";
        req.body = js::stringify(body);
        req.headers = auth_headers;
        req.timeout_ms = POST_TIMEOUT_MS;
        const http::Response res = http::request(url, req);
        if (!res.ok()) return std::nullopt;
        const auto json = js::parse(res.body);
        if (!json) return std::nullopt;
        const Json* qid = prop(&*json, "question_id");
        return qid && qid->is_number() ? std::optional<double>(qid->as_number()) : std::nullopt;
    } catch (...) {
        return std::nullopt;  // best-effort
    }
}

Json AnswerQuestionBody::to_json() const {
    Json o = Json::object();
    o.set("question_id", question_id);
    if (answer_index) {
        o.set("answer_index", *answer_index);
    } else if (answer_indices) {
        Json arr = Json::array();
        for (double i : *answer_indices) arr.push_back(i);
        o.set("answer_indices", std::move(arr));
    } else if (other_text) {
        o.set("other_text", *other_text);
    }
    return o;
}

AnswerPost post_answer_question(const std::string& base_url, const std::string& session_id, const AnswerQuestionBody& body,
                          const http::Headers& auth_headers) {
    try {
        const std::string url = session_url(base_url, session_id, "/answer-question");
        http::Request req;
        req.method = "POST";
        req.body = js::stringify(body.to_json());
        req.headers = auth_headers;
        req.timeout_ms = POST_TIMEOUT_MS;
        const http::Response res = http::request(url, req);
        if (res.ok()) return AnswerPost::accepted;
        return res.status >= 500 ? AnswerPost::unknown : AnswerPost::refused;
    } catch (const http::NetworkError& e) {
        return e.maybe_sent ? AnswerPost::unknown : AnswerPost::refused;
    } catch (...) {
        return AnswerPost::refused;  // best-effort
    }
}

bool is_same_answer(const AnswerQuestionBody& body, double answer_index, const std::string& answer_text) {
    if (body.answer_index) return *body.answer_index == answer_index;
    if (body.answer_indices) return !body.answer_indices->empty() && body.answer_indices->front() == answer_index;
    return body.other_text && str::trim(*body.other_text) == str::trim(answer_text);
}

void post_resolve_question(const std::string& base_url, const std::string& session_id, double question_id,
                           const http::Headers& auth_headers) {
    try {
        const std::string url =
            session_url(base_url, session_id, "/pending-question/" + js::to_string(Json(question_id)) + "/resolve");
        http::Request req;
        req.method = "POST";
        req.headers = auth_headers;
        req.headers.emplace_back("content-type", "application/json");
        req.timeout_ms = POST_TIMEOUT_MS;
        http::request(url, req);
    } catch (...) {
        // best-effort
    }
}

bool provider_supports_ask_user_question(const ProviderConfig& provider) { return provider.name == "claude"; }

}  // namespace lictor
