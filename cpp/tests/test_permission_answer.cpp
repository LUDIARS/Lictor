// Domain: permission-governance
#include "test_permission_answer.hpp"

#include <future>
#include <memory>
#include <string>

#include "check.hpp"
#include "lictor/event_reactor.hpp"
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
    const auto sidecar = start_sidecar(ctx);
    const auto answer = [&](const std::string& request, const std::string& decision) {
        const rt::JsScope js;
        return sidecar->answer_permission(request, decision).handled;
    };
    const auto dialog = [&](int at) {
        portus::FetchRequest req;
        req.method = "POST";
        req.body = R"({"message":"Claude needs your permission to use Bash"})";
        static_cast<void>(portus::fetch("http://127.0.0.1:" + std::to_string(sidecar->port) + "/v1/internal/notification", req));
        return asked[at].get_future().get();
    };

    const std::string first = dialog(0);
    check(!answer("unknown", "allow") && keys.empty(), "an unknown request presses nothing");
    check(answer(first, "allow") && keys == "\r", "allow presses Enter");
    check(!answer(first, "allow") && !answer(first, "deny") && keys == "\r", "the same answer again presses nothing");
    check(answer(dialog(1), "deny") && keys == "\r\x1b", "deny presses Escape");
    sidecar->close();
    registry.close();
}

}  // namespace

void permission_answers() {
    reactor();
    keystrokes();
}

}  // namespace lictor::tests
