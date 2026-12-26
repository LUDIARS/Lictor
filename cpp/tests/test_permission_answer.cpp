// Domain: permission-governance
#include "test_permission_answer.hpp"

#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/submit_watchdog.hpp"
#include "lictor/rt.hpp"
#include "lictor/sidecar.hpp"
#include "portus/net.hpp"
#include "portus/http.hpp"

namespace lictor::tests {

namespace {

Json answered(const std::string& session, const std::string& request, const std::string& decision) {
    return Json::object({{"type", "permission.answered"}, {"target_session_id", session}, {"request_id", request}, {"decision", decision}});
}

// Which answers reach the callback at all.
void reactor() {
    std::string seen;
    ReactorContext rc;
    rc.own_session_id = "me";
    rc.on_answer_permission = [&](const std::string& request, const std::string& decision) { seen += request + "=" + decision + ";"; };
    react_to_event(answered("other", "p", "allow"), rc);
    react_to_event(answered("me", "", "allow"), rc);
    react_to_event(answered("me", "p", "ask"), rc);
    react_to_event(answered("me", "p", "\r"), rc);
    react_to_event(*js::parse(R"({"type":"permission.answered","request_id":"p","decision":"allow"})"), rc);
    react_to_event(*js::parse(R"({"type":"permission.answered","target_session_id":"me","request_id":7,"decision":"allow"})"), rc);
    check(seen.empty(), "another session's answer and a broken one do nothing: " + seen);
    react_to_event(answered("me", "p", "allow"), rc);
    react_to_event(answered("me", "q", "deny"), rc);
    check(seen == "p=allow;q=deny;", "this session's answers arrive: " + seen);
    rc.on_answer_permission = {};
    react_to_event(answered("me", "p", "allow"), rc);
}

// From the card to the key, through the sidecar.
void keystrokes() {
    std::promise<std::string> asked[2];
    int cards = 0;
    portus::HttpServerOptions options;
    options.routes.emplace_back("POST", "/v1/sessions/{id}/permission-request", [&](portus::RequestContext& rc) -> portus::Reply {
        if (cards < 2) asked[cards++].set_value(js::parse(rc.body)->at("request_id").as_string());
        return portus::Reply(200, "{\"ok\":true}");
    });
    portus::HttpServer registry(rt::loop(), std::move(options));
    ConcordiaConfig cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(registry.listen(0, "127.0.0.1"));

    std::string keys;  // under the js lock
    const auto ctx = std::make_shared<SidecarContext>();
    ctx->session_id = "s1";
    ctx->concordia = std::make_shared<ConcordiaClient>(cfg);
    ctx->pty_writer = [&](const std::string& data) { keys += data; };
    ctx->permission_audit = std::make_shared<PermissionAuditWriter>(PermissionAuditWriter{[](const PermissionAuditEntry&) {}, std::nullopt});
    const auto gate = std::make_shared<PendingQuestionGate>([&](const std::string& text) { keys += text; });
    ctx->permission_hold = std::make_shared<PermissionHold>(gate);
    const auto sidecar = start_sidecar(ctx);
    const auto post = [&](const std::string& path, const std::string& body) {
        portus::FetchRequest req;
        req.method = "POST";
        req.body = body;
        return portus::fetch("http://127.0.0.1:" + std::to_string(sidecar->port) + path, req).status;
    };
    const auto answer = [&](const std::string& request, const std::string& decision) {
        const rt::JsScope js;
        return sidecar->answer_permission(request, decision).handled;
    };
    const auto dialog = [&](int at) {
        static_cast<void>(post("/v1/internal/notification", R"({"message":"Claude needs your permission to use Bash"})"));
        return asked[at].get_future().get();
    };

    const std::string first = dialog(0);
    check(post("/v1/rename", R"({"text":"t"})") == 409 && post("/v1/slash", R"({"cmd":"clear"})") == 409 &&
              post("/v1/runtime/model-effort", R"({"model":"m","effort":"high"})") == 409 && keys.empty(),
          "a command is refused while a permission is open");
    check(!answer("unknown", "allow") && keys.empty(), "an unknown request presses nothing");
    check(answer(first, "allow") && keys == "\r", "allow presses Enter");
    check(!answer(first, "allow") && !answer(first, "deny") && keys == "\r", "the same answer again presses nothing");
    check(answer(dialog(1), "deny") && keys == "\r\x1b", "deny presses Escape");
    sidecar->close();
    registry.close();
}

using Sent = std::vector<std::string>;

struct Stage {
    Sent sent;
    Sent dropped;
    std::vector<std::function<void()>> timers;
    std::shared_ptr<PendingQuestionGate> gate = std::make_shared<PendingQuestionGate>(
        [this](const std::string& t) { sent.push_back(t); }, [](const std::string&) {},
        [this](const InjectHoldDrop& d) { dropped.push_back(d.reason + "/" + d.source.value_or("-") + "/" + std::to_string(d.chars)); });
    std::shared_ptr<PermissionHold> hold = std::make_shared<PermissionHold>(gate, [this](int, std::function<void()> run) { timers.push_back(std::move(run)); });

    bool human(const std::string& text) const { return gate->should_defer(text, {true, "discord:1:2:3"}); }
    bool robot(const std::string& text) const { return gate->should_defer(text, {false, "auto:x"}); }
    void settle() {
        for (const auto& run : std::exchange(timers, {})) run();
    }
};

// tests/permission-hold.test.ts, case by case.
void text_waits() {
    {
        Stage s;
        s.hold->asked("p1", "toolu_1");
        check(s.human("one") && s.robot("two"), "text waits, whoever sent it");
        s.hold->answered_request("other");
        check(s.timers.empty(), "another request's answer ends nothing");
        s.hold->answered_request("p1");
        check(s.sent.empty() && s.hold->is_open(), "it waits until the dialog is gone");
        s.settle();
        check(s.sent == Sent{"one", "two"} && !s.hold->is_open() && !s.human("three"), "then it goes out in order");
    }
    {
        Stage s;
        s.hold->asked("p1", std::nullopt);
        check(s.human("text") && !s.robot("\r"), "a bare Enter is the answer, even when text is waiting");
        s.hold->answered();
        s.settle();
        check(s.sent == Sent{"text"}, "and the text follows it");
        s.gate->open_question("q");
        s.hold->asked("p2", std::nullopt);
        check(s.robot("\r"), "an open picker still holds Enter");
    }
    const std::vector<std::pair<std::function<void(PermissionHold&)>, bool>> ends{
        {[](auto& h) { h.note_tool_result("toolu_1"); }, true}, {[](auto& h) { h.note_tool_result("toolu_2"); }, false},
        {[](auto& h) { h.note_idle(); }, true},                 {[](auto& h) { h.note_local_keys("\r"); }, true},
        {[](auto& h) { h.note_local_keys("2"); }, false},       {[](auto& h) { h.note_local_keys("\x1b[B"); }, false},
    };
    for (std::size_t i = 0; i < ends.size(); ++i) {
        Stage s;
        s.hold->asked("p1", "toolu_1");
        s.human("text");
        ends[i].first(*s.hold);
        s.settle();
        check(!s.sent.empty() == ends[i].second, "what ends it: " + std::to_string(i));
    }
    {
        Stage s;
        s.hold->note_tool_result("toolu_1");
        s.hold->asked("p1", "toolu_1");
        check(!s.hold->is_open(), "a notification after the result opens nothing");
        s.hold->asked("p1", "a");
        s.hold->asked("p2", "b");
        s.human("text");
        s.hold->answered();
        s.settle();
        check(s.sent.empty(), "the second dialog keeps the text waiting");
        s.hold->answered_request("p2");
        s.settle();
        check(s.sent == Sent{"text"}, "until it is answered too");
    }
    {
        Stage s;
        s.gate->open_question("marker:1", "automatic");
        s.hold->asked("p1", "a");
        s.robot("from a robot");
        s.human("from a human");
        s.hold->answered();
        s.settle();
        check(s.sent == Sent{"from a human"}, "an open question still holds the automatic text");
        s.gate->resolve_question("marker:1");
        check(s.sent == Sent{"from a human", "from a robot"}, "and lets it go when it is answered");
    }
    {
        Stage s;
        s.hold->asked("p1", "a");
        for (std::size_t i = 0; i <= kMaxPermissionHeld; ++i) s.human("t" + std::to_string(i));
        check(s.gate->deferred_count() == kMaxPermissionHeld && s.dropped == Sent{"hold_queue_full/discord:1:2:3/2"}, "too many: the oldest is reported");
        s.gate->force_clear();
        check(s.dropped.size() == 1 + kMaxPermissionHeld && s.dropped[1] == "session_ending/discord:1:2:3/2", "a session that ends first reports each text");
        s.hold->answered();
        s.settle();
        check(s.sent.empty(), "an answer after that writes nothing");
    }
}

void watchdog_waits() {
    std::promise<void> pressed;
    bool paused = true;  // under the js lock
    int asked = 0;
    std::string keys;
    SubmitWatchdogOptions options;
    options.write = [&](std::string_view d) {
        keys += d;
        pressed.set_value();
    };
    options.timeout_ms = 5;
    options.max_retries = 1;
    options.paused = [&] {
        if (++asked == 4) paused = false;
        return paused;
    };
    std::optional<SubmitWatchdog> watchdog;
    {
        const rt::JsScope js;
        watchdog.emplace(create_submit_watchdog(options));
        watchdog->arm(std::nullopt);
    }
    pressed.get_future().wait();
    const rt::JsScope js;
    check(asked == 4 && keys == "\r", "no Enter and no retry while a permission is open");
    watchdog->stop();
}

}  // namespace

void permission_answers() {
    text_waits();
    watchdog_waits();
    reactor();
    keystrokes();
}

}  // namespace lictor::tests
