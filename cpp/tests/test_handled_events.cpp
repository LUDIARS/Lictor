// Domain: context-injection
// One request, one run: events that arrive twice, answers whose fate is unknown, a launch ticket used twice.
#include "test_handled_events.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/ask_question_relay.hpp"
#include "lictor/concordia_session.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/handled_events.hpp"
#include "lictor/http.hpp"
#include "lictor/rt.hpp"

namespace lictor::tests {

namespace {

struct Session {
    HandledEvents handled;
    std::vector<std::string> typed, dropped;

    void receive(const std::string& event) {
        ReactorContext rc;
        rc.own_session_id = "me";
        rc.handled = &handled;
        rc.on_inject = [&](const std::string& text, const auto&) { typed.push_back(text); };
        rc.on_answer_question = [&](const AnswerQuestion& a) { typed.push_back(a.text); };
        rc.on_drop = [&](const InjectDrop& d) { dropped.push_back(d.event_type + "/" + d.reason + "/" + d.source.value_or("-")); };
        react_to_event(*js::parse(event), rc);
    }
    std::size_t typed_now() { return std::exchange(typed, {}).size(); }
};

std::string inject(const std::string& text, const std::string& more = "") {
    return R"({"type":"session.inject","target_session_id":"me","source":"s","text":")" + text + "\"" + more + "}";
}

std::string answered(int question, const std::string& text, const std::string& session = "me") {
    return R"({"type":"question.answered","target_session_id":")" + session + R"(","question_id":)" + std::to_string(question) +
           R"(,"answer_index":0,"answer_text":")" + text + "\"}";
}

void injects() {
    Session s;
    s.receive(inject("go on"));
    s.receive(inject("go on"));
    check(s.typed_now() == 2 && s.dropped.empty(), "without a delivery id the same text sent twice is typed twice");
    s.receive(inject("go on", R"(,"delivery_id":"d1")"));
    s.receive(inject("go on", R"(,"delivery_id":"d2")"));
    check(s.typed_now() == 2 && s.dropped.empty(), "two deliveries of the same text are two requests");
    s.receive(inject("go on", R"(,"delivery_id":"d1")"));
    s.receive(inject("stop", R"(,"delivery_id":"d2")"));
    check(s.typed_now() == 0 && s.dropped == std::vector<std::string>{"session.inject/duplicate_delivery/s", "session.inject/delivery_conflict/s"},
          "a repeated delivery, or its id with another text, is left out and reported");
    s.receive(inject("a", R"(,"delivery_id":7)"));
    s.receive(inject("a", R"(,"delivery_id":7)"));
    s.receive(inject("a", R"(,"delivery_id":"")"));
    s.receive(inject("a", R"(,"delivery_id":"")"));
    check(s.typed_now() == 4, "an id that is not a name is no id");
    s.receive(R"({"type":"session.inject","target_session_id":"other","text":"x","delivery_id":"d3"})");
    s.receive(inject("mine", R"(,"delivery_id":"d3")"));
    check(s.typed_now() == 1, "another session's delivery does not use up the id");

    HandledEvents many;
    using Seen = HandledEvents::Seen;
    bool all_new = true;
    for (std::size_t i = 0; i <= HandledEvents::kRemembered; ++i) all_new = many.inject(std::to_string(i), "t", {}) == Seen::first && all_new;
    check(all_new && many.inject("1", "t", {}) == Seen::repeated && many.inject("0", "t", {}) == Seen::first, "only the oldest is forgotten");
}

void answers() {
    Session s;
    s.receive(answered(7, "yes", "other"));
    s.receive(answered(7, "yes"));
    s.receive(answered(7, "yes"));
    s.receive(answered(8, "yes"));
    check(s.typed == std::vector<std::string>{"yes", "yes"} && s.dropped == std::vector<std::string>{"question.answered/duplicate_delivery/-"},
          "a question takes one answer; the next question takes its own");
    s.handled.forget_answer(7);
    s.receive(answered(7, "yes"));
    check(s.typed.size() == 3, "an answer that never reached the terminal may come again");
}

// The answer typed at the terminal, sent to the registry.
void local_answers() {
    AnswerQuestionBody body;
    body.question_id = 7;
    body.answer_index = 1;
    std::optional<int> status;  // none: the connection breaks
    bool maybe_sent = true;
    http::mount("answers:", [&](const std::string&, const http::Request&) -> http::Response {
        if (!status) throw http::NetworkError("lost", maybe_sent);
        return {*status, "{}", {}};
    });
    const auto post = [&] { return post_answer_question("answers:", "me", body); };
    check(post() == AnswerPost::unknown, "no answer in time: it may have been recorded");
    maybe_sent = false;
    check(post() == AnswerPost::refused, "never sent: it was not");
    status = 200;
    check(post() == AnswerPost::accepted, "accepted");
    status = 409;
    check(post() == AnswerPost::refused, "somebody else was first");
    status = 503;
    check(post() == AnswerPost::unknown, "a failing registry may have recorded it");
    http::mount("answers:", {});

    check(is_same_answer(body, 1, "B") && !is_same_answer(body, 0, "A"), "one option");
    body.answer_index.reset();
    body.answer_indices = {{2, 0}};
    check(is_same_answer(body, 2, "C, A") && !is_same_answer(body, 0, "A"), "several options come back as the first");
    body.answer_indices.reset();
    body.other_text = "as you like ";
    check(is_same_answer(body, -1, "as you like") && !is_same_answer(body, -1, "no"), "free text");
}

void launch_tickets() {
    using Kind = ConcordiaError::Kind;
    const proc::Env launched{{"CONCORDIA_SPAWN_ID", "ticket"}, {"CONCORDIA_SPAWN_CWD_MODE", "provided"}};
    const auto refused = [&](Kind kind, int status, const proc::Env& env) { return launch_ticket_refused(ConcordiaError(kind, "x", status), env); };
    check(refused(Kind::rejected, 401, launched) && refused(Kind::rejected, 409, launched), "a used ticket starts nothing");
    check(!refused(Kind::rejected, 400, launched) && !refused(Kind::unavailable, 0, launched) && !refused(Kind::outcome_unknown, 0, launched),
          "a registry that is down, or fails otherwise, does not stop a launch");
    check(!refused(Kind::rejected, 401, {}) && !refused(Kind::rejected, 409, {}), "neither does anything stop a launch by hand");
    auto nested = launched;
    nested["LICTOR_PID"] = "42";
    check(!refused(Kind::rejected, 401, nested), "nor one typed inside a wrapped CLI, which only inherits the ticket");
}

}  // namespace

void handled_events() {
    const rt::JsScope js;
    injects();
    answers();
    local_answers();
    launch_tickets();
}

}  // namespace lictor::tests
