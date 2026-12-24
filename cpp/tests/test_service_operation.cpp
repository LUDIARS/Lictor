// Domain: session-coordination
#include "test_service_operation.hpp"

#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/rt.hpp"
#include "lictor/service_operation.hpp"
#include "lictor/sidecar.hpp"
#include "portus/http.hpp"
#include "portus/net.hpp"

namespace lictor::tests {

namespace {

// Plays Concordia's testing routes and Excubitor's control route, and keeps the order of the calls.
class Services {
public:
    Services() {
        portus::HttpServerOptions options;
        options.routes.emplace_back("POST", "/v1/testing/claim", [this](portus::RequestContext& rc) { return on("claim " + rc.body, claim); });
        options.routes.emplace_back("POST", "/v1/testing/release", [this](portus::RequestContext&) { return on("release", release); });
        options.routes.emplace_back("POST", "/api/v1/services/{code}/control", [this](portus::RequestContext& rc) {
            const std::string* actor = rc.headers.find("x-excubitor-actor");
            std::this_thread::sleep_for(std::chrono::milliseconds(control_ms));
            return on("control " + rc.path + " " + rc.body + " " + (actor ? *actor : ""), control);
        });
        server_ = std::make_unique<portus::HttpServer>(rt::loop(), std::move(options));
        url = "http://127.0.0.1:" + std::to_string(server_->listen(0, "127.0.0.1"));
    }
    ~Services() { server_->close(); }

    struct Answer {
        int status = 200;
        std::string body;
        int failures_first = 0;  // answers 500 this many times before it
    };
    Answer claim{200, R"({"ok":true,"claim":{},"conflicts":[]})", 0};
    Answer release{200, R"({"ok":true,"released":1})", 0};
    Answer control{200, R"({"ok":true,"action":"restart","exit_code":0})", 0};
    int control_ms = 0;
    std::string url;

    std::vector<std::string> take_calls() {
        std::lock_guard lock(mu_);
        return std::exchange(calls_, {});
    }

private:
    portus::Reply on(const std::string& call, Answer& answer) {
        std::lock_guard lock(mu_);
        calls_.push_back(call);
        if (answer.failures_first > 0) {
            --answer.failures_first;
            return portus::Reply(500, "{}");
        }
        return portus::Reply(answer.status, answer.body);
    }

    std::mutex mu_;
    std::vector<std::string> calls_;
    std::unique_ptr<portus::HttpServer> server_;
};

constexpr const char* kNowhere = "http://127.0.0.1:1";

std::string operate(const std::string& concordia_url, const std::string& excubitor_url, const std::string& action) {
    ConcordiaConfig cfg;
    cfg.base_url = concordia_url;
    ConcordiaClient concordia(cfg);
    ServiceOperationTimes quick;
    quick.operate_ms = 2'000;
    quick.release_window_ms = 300;
    quick.release_retry_ms = 20;
    return js::stringify(operate_service(concordia, excubitor_url, {"s1", "Rv", action, std::nullopt, "main"}, quick));
}

void outcomes() {
    Services s;
    check(operate(s.url, s.url, "restart") ==
              R"({"ok":true,"control":{"ok":true,"action":"restart","exit_code":0},"claim":"released"})",
          "a service is operated");
    const auto calls = s.take_calls();
    check(calls.size() == 3 &&
              calls[0] == R"(claim {"session_id":"s1","service":"Rv","branch":"main","note":"restart via implementation tool"})" &&
              calls[1] == R"(control /api/v1/services/Rv/control {"action":"restart"} lictor:s1)" && calls[2] == "release",
          "declared, operated, released");

    s.claim.body = R"({"ok":true,"conflicts":[{"session_id":"s2"}]})";
    check(operate(s.url, s.url, "restart") ==
              R"({"ok":false,"reason":"testing_claim_conflict","conflicts":[{"session_id":"s2"}],"claim":"released"})",
          "a conflict names the other session");
    check(s.take_calls().size() == 2, "a conflict does not reach Excubitor and leaves no declaration");
    s.claim = {409, R"({"error":"workflow_disabled"})", 0};
    check(operate(s.url, s.url, "start") == R"({"ok":false,"reason":"testing_claim_unavailable"})", "a refused declaration stops the start");
    s.claim = {200, R"({"conflicts":[]})", 0};
    s.take_calls();

    s.control = {502, R"({"ok":false,"exit_code":1})", 0};
    check(operate(s.url, s.url, "stop") ==
              R"({"ok":false,"reason":"excubitor_failed","control":{"ok":false,"exit_code":1},"claim":"released"})",
          "a failed operation keeps Excubitor's answer");
    s.control = {404, R"({"error":"not_found"})", 0};
    check(operate(s.url, s.url, "stop") == R"({"ok":false,"reason":"service_not_found","claim":"released"})", "an unknown service");
    check(operate(s.url, kNowhere, "stop") == R"({"ok":false,"reason":"excubitor_unreachable","claim":"released"})", "Excubitor is down");
    s.control = {200, R"({"ok":true})", 0};
    s.control_ms = 2'300;
    check(operate(s.url, s.url, "stop") == R"({"ok":false,"reason":"excubitor_outcome_unknown","claim":"released"})", "Excubitor does not answer in time");
    s.control_ms = 0;

    s.release.failures_first = 3;
    check(operate(s.url, s.url, "restart") == R"({"ok":true,"control":{"ok":true},"claim":"released"})", "the release is tried again");
    s.release.failures_first = 1'000;
    check(operate(s.url, s.url, "restart") == R"({"ok":true,"control":{"ok":true},"claim":"release_failed"})", "the release gives up");

    check(operate(kNowhere, s.url, "start") == R"({"ok":true,"control":{"ok":true},"claim":"unrecorded"})", "a stopped Concordia can be started");
    s.take_calls();
    check(operate(kNowhere, s.url, "stop") == R"({"ok":false,"reason":"testing_claim_unavailable"})" &&
              operate(kNowhere, s.url, "restart") == R"({"ok":false,"reason":"testing_claim_unavailable"})" && s.take_calls().empty(),
          "nothing is stopped without a declaration");
}

void through_the_sidecar() {
    Services s;
    s.control_ms = 1'500;
    auto ctx = std::make_shared<SidecarContext>();
    ctx->session_id = "s1";
    ConcordiaConfig cfg;
    cfg.base_url = s.url;
    ctx->concordia = std::make_shared<ConcordiaClient>(cfg);
    ctx->excubitor_url = s.url;
    const auto sidecar = start_sidecar(ctx);
    const auto post = [&] {
        portus::FetchRequest req;
        req.method = "POST";
        req.body = R"({"service_code":" Rv ","action":"stop"})";
        return portus::fetch("http://127.0.0.1:" + std::to_string(sidecar->port) + "/v1/implementation-tools/service", req);
    };
    auto first = std::async(std::launch::async, post);
    for (int i = 0; i < 100 && s.take_calls().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    check(post().body == R"({"ok":false,"reason":"operation_in_progress"})", "one operation at a time");
    check(first.get().body.starts_with(R"({"ok":true)"), "the first one goes on");
    check(post().body.starts_with(R"({"ok":true)"), "and then the next may start");

    auto last = std::async(std::launch::async, [&] {
        try {
            return post().status;
        } catch (const std::exception&) {
            return 0;  // the closing sidecar may cut the connection
        }
    });
    s.take_calls();
    for (int i = 0; i < 100 && s.take_calls().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto closing = std::chrono::steady_clock::now();
    sidecar->close();
    check(std::chrono::steady_clock::now() - closing < std::chrono::milliseconds(1'000), "closing does not wait for the operation");
    check(last.get() != 200, "its caller is told");
    std::this_thread::sleep_for(std::chrono::milliseconds(1'700));  // let the operation end before its services go away
}

}  // namespace

void service_operations() {
    check(excubitor_base_url({}) == "http://127.0.0.1:17332" && excubitor_base_url({{"EXCUBITOR_URL", " http://x:1// "}}) == "http://x:1" &&
              excubitor_base_url({{"EXCUBITOR_URL", "http://x"}, {"CONCORDIA_EXCUBITOR_URL", "http://y"}}) == "http://y",
          "Excubitor's address");
    outcomes();
    through_the_sidecar();
}

}  // namespace lictor::tests
