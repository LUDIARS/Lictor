// Domain: session-coordination
#include "test_work_chains.hpp"

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "check.hpp"
#include "lictor/concordia.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_shutdown.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/work_chains.hpp"
#include "portus/http.hpp"
#include "portus/net.hpp"

namespace lictor::tests {

namespace {

// Concordia and Excubitor in one: every path gives its answer after its delay.
class Others {
public:
    struct Answer {
        int status = 200;
        std::string body = "{}";
        int delay_ms = 0;
    };
    explicit Others(std::map<std::string, Answer> answers) : answers_(std::move(answers)) {
        portus::HttpServerOptions options;
        for (const auto& [path, answer] : answers_) {
            options.routes.emplace_back("POST", path, [this, &answer = answer](portus::RequestContext&) {
                ++calls;
                std::this_thread::sleep_for(std::chrono::milliseconds(answer.delay_ms));
                return portus::Reply(answer.status, answer.body);
            });
        }
        server_ = std::make_unique<portus::HttpServer>(rt::loop(), std::move(options));
        url = "http://127.0.0.1:" + std::to_string(server_->listen(0, "127.0.0.1"));
    }
    ~Others() { server_->close(); }
    std::string url;
    std::atomic<int> calls = 0;

private:
    std::map<std::string, Answer> answers_;
    std::unique_ptr<portus::HttpServer> server_;
};

struct Seen {
    int status = 0;
    Json body;
    std::string state() const { return text("chainState"); }
    std::string code() const {
        const Json* error = body.find("error");
        return error && error->is_object() ? error->at("code").as_string() : std::string();
    }
    std::string text(const char* key) const {
        const Json* v = body.find(key);
        return v && v->is_string() ? v->as_string() : std::string();
    }
    // "claim=succeeded operate=failed(excubitor-failed)": the steps below the root, by id.
    std::string steps() const {
        std::map<std::string, std::string> rows;
        for (const auto& row : body.at("trace").items()) {
            if (row.at("unit") == Json("1")) continue;
            std::string line = row.at("name").as_string() + "=" + row.at("status").as_string();
            if (const Json* error = row.find("error")) line += "(" + error->at("kind").as_string() + ")";
            rows[row.at("unit").as_string()] = line;
        }
        std::string out;
        for (const auto& [unit, line] : rows) out += (out.empty() ? "" : " ") + line;
        return out;
    }
    std::string data() const {
        const Json* v = body.find("data");
        return v ? js::stringify(*v) : std::string();
    }
};

class Tools {
public:
    explicit Tools(const std::string& url, std::shared_ptr<SessionShutdown> shutdown = nullptr) {
        ConcordiaConfig cfg;
        cfg.base_url = url;
        ctx = std::make_shared<SidecarContext>();
        ctx->concordia = std::make_shared<ConcordiaClient>(cfg);
        ctx->session_id = "s1";
        ctx->excubitor_url = url;
        ctx->shutdown = std::move(shutdown);
        sidecar_ = start_sidecar(ctx);
    }
    ~Tools() { sidecar_->close(); }
    Seen send(const std::string& method, const std::string& path, const std::string& body = "") const {
        portus::FetchRequest request;
        request.method = method;
        if (!body.empty()) {
            request.body = body;
            request.headers = {{"content-type", "application/json"}};
        }
        request.timeout_ms = 10'000;
        const auto res = portus::fetch("http://127.0.0.1:" + std::to_string(sidecar_->port) + path, request);
        return {res.status, js::parse(res.body).value_or(Json())};
    }
    // `items` are the operation's own, with a trailing comma when there are any.
    Seen ask(const std::string& path, const std::string& items, const std::string& chain, int wait_ms = 1'000) const {
        return send("POST", path, "{" + items + R"("ctx":{"chain":")" + chain + R"(","call":"1","unitLimit":256,"waitMs":)" + std::to_string(wait_ms) + "}}");
    }
    // Reads until the chain is over.
    Seen end_of(const std::string& chain) const {
        Seen out;
        for (int i = 0; i < 400; ++i) {
            out = send("GET", "/api/chains/" + chain + "/1?afterSeq=0");
            if (out.state() != "pending") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return out;
    }
    std::shared_ptr<SidecarContext> ctx;

private:
    std::shared_ptr<Sidecar> sidecar_;
};

constexpr const char* kService = "/v1/implementation-tools/service";
constexpr const char* kRestart = R"("service_code":"Rv","action":"restart",)";

void services() {
    std::map<std::string, Others::Answer> answers{{"/v1/testing/claim", {200, R"({"conflicts":[]})"}},
                                                  {"/v1/testing/release", {}},
                                                  {"/api/v1/services/{code}/control", {200, R"({"ok":true,"took":1.5})", 400}}};
    {
        Others others(answers);
        const Tools tools(others.url);
        const auto first = tools.ask(kService, kRestart, "c-1", 100);
        check(first.status == 200 && first.state() == "pending" &&
                  first.steps() == "session=running claim=succeeded operate=running release=accepted",
              "a slow operation answers in time with the steps so far: " + js::stringify(first.body));
        check(tools.ask(kService, kRestart, "c-1", 1).state() == "pending", "the same request again");
        check(tools.ask(kService, R"("service_code":"Rv","action":"stop",)", "c-1", 1).code() == "CHAIN_CONFLICT", "the same chain for something else");
        check(tools.ask(kService, kRestart, "c-2", 1).status == 429, "another operation waits its turn");
        check(tools.send("POST", kService, R"({"service_code":"Rv","action":"stop"})").text("reason") == "operation_in_progress", "also when it is asked for the old way");
        check(tools.send("POST", "/api/chains/c-1/1/cancel", R"({"cancelId":"x","reason":"y"})").code() == "CHAIN_CANCEL_UNSUPPORTED", "it cannot be cancelled");
        const auto end = tools.end_of("c-1");
        check(end.state() == "succeeded" && end.data() == R"({"claim":"released"})" &&
                  end.steps() == "session=succeeded claim=succeeded operate=succeeded release=succeeded",
              "and it ends: " + js::stringify(end.body));
        check(others.calls == 3, "nothing ran twice");
        check(js::stringify(tools.send("POST", kService, R"({"service_code":"Rv","action":"restart"})").body) ==
                  R"({"ok":true,"control":{"ok":true,"took":1.5},"claim":"released"})",
              "without ctx the answer is the one from before");
    }
    answers["/api/v1/services/{code}/control"] = {404, "{}"};
    {
        Others others(answers);
        const auto end = Tools(others.url).ask(kService, kRestart, "c-1");
        check(end.state() == "failed" && end.steps() == "session=failed(child-failed) claim=succeeded operate=failed(service-not-found) release=succeeded",
              "a failed operation still drops the declaration: " + js::stringify(end.body));
    }
    answers["/v1/testing/claim"] = {200, R"({"conflicts":[{"session_id":"s2","service":"Rv"}]})"};
    Others others(answers);
    const auto end = Tools(others.url).ask(kService, kRestart, "c-1");
    check(end.state() == "failed" && end.steps() == "session=failed(child-failed) claim=failed(testing-claim-conflict) operate=skipped release=succeeded" &&
              js::stringify(end.body).find(R"("conflicts":[{"session":"s2","service":"Rv"}])") != std::string::npos,
          "a conflict names the other session: " + js::stringify(end.body));
}

void submissions() {
    const std::string bind = "/v1/implementation-tools/bind", review = "/v1/implementation-tools/review", direct = "/v1/prs/local/direct";
    const std::string where = R"("cwd":"/w","task":"t",)", repo = R"("repo_path":"/w","branch":"b",)";
    {
        Others others({{bind, {200, R"({"ok":true,"project_code":"Lt","branch":"b"})"}},
                       {review, {200, R"({"submitted":false,"resubmitted":true,"pullRequest":{"id":"p1"}})"}},
                       {direct, {200, R"({"submitted":true,"pullRequest":{"id":"p2"}})"}}});
        const Tools tools(others.url);
        const auto bound = tools.ask(bind, where, "c-1");
        check(bound.state() == "succeeded" && bound.data() == R"({"branch":"b","projectCode":"Lt"})", "a binding: " + js::stringify(bound.body));
        check(tools.ask(review, "", "c-2").data() == R"({"prId":"p1","state":"resubmitted","retried":true})", "a review asked for again");
        check(tools.ask("/v1/pr/submit", repo, "c-3").data() == R"({"prId":"p2","state":"submitted","retried":false})", "a submitted branch");
        check(tools.ask(bind, R"("cwd":"",)", "c-4").status == 400 && tools.ask(bind, R"("cwd":"",)", "c-4").code() == "CHAIN_INVALID_ARGUMENT", "a wrong request starts nothing");
        check(tools.send("POST", bind, R"({"cwd":"/w","task":"t","ctx":{}})").code() == "CHAIN_INVALID_ARGUMENT", "neither does a wrong ctx");
        check(tools.send("GET", "/api/chains/c-9/1?afterSeq=0").status == 404 && tools.send("GET", "/api/chains/c-1").status == 404, "an unknown chain");
    }
    {
        Others others({{bind, {409, R"({"error":"implementation_bind_failed","stage":"repository","reason":"git_not_repository","binding":"unchanged"})"}},
                       {review, {409, R"({"error":"implementation_review_failed"})"}},
                       {direct, {502, ""}}});
        const Tools tools(others.url);
        check(tools.ask(bind, where, "c-1").steps() == "inspect=failed(git-not-repository) save=skipped", "a binding that is refused");
        check(tools.ask(review, "", "c-2").steps() == "resolve=succeeded submit=failed(submit-refused)", "a review that is refused");
        const auto unknown = tools.ask("/v1/pr/submit", repo, "c-3");
        check(unknown.state() == "failed" && unknown.steps() == "checkout=succeeded submit=failed(submit-unknown)", "a submission without an answer");
    }
    Others others({{bind, {500, ""}}, {direct, {200, R"({"submitted":false,"reason":"no_commits"})"}}});
    Tools tools(others.url);
    check(tools.ask(bind, where, "c-1").steps() == "inspect=succeeded save=failed(upstream-unavailable)", "a binding without an answer may have been written");
    check(tools.ask("/v1/pr/submit", repo, "c-2").steps() == "checkout=succeeded submit=failed(submit-refused)", "nothing to submit");
    tools.ctx->session_id.reset();
    const auto alone = tools.ask(review, "", "c-3");
    check(alone.status == 503 && alone.code() == "CHAIN_UNAVAILABLE", "a session that is not registered");
}

// Runs `work` as its own chain and returns how it ended.
Seen run_alone(ChainWork work) {
    const auto chains = SidecarChains::create();
    const auto answer = chains->begin(R"({"ctx":{"chain":"c-1","call":"1","unitLimit":256,"waitMs":5000}})", std::move(work));
    chains->close();
    return {answer.status, js::parse(answer.body).value_or(Json())};
}

void worktrees() {
    using structor::StructorOutcome;
    const auto end = [](StructorOutcome outcome) { return run_alone(worktree_operate_chain("add", [outcome] { return outcome; })); };
    const auto done = end({"done", 0, "add", Json::object({{"path", "/w"}, {"branch", "b"}, {"took", 1.5}}), std::nullopt});
    check(done.state() == "succeeded" && done.data() == R"({"op":"add","path":"/w","branch":"b"})", "a worktree: " + js::stringify(done.body));
    check(end({"refused", 3, {}, {}, std::pair<std::string, std::string>{"dirty", "x"}}).steps() == "apply=failed(refused)", "a refusal");
    check(end({"error", {}, {}, {}, std::pair<std::string, std::string>{"structor_outcome_unknown", ""}}).steps() == "apply=failed(structor-outcome-unknown)", "no answer in time");
    check(run_alone({.number = 9, .name = "broken", .timeout_ms = 1'000, .run = [](ChainRun&) { throw std::runtime_error("x"); }}).state() == "failed", "work that breaks ends its chain");
}

void shutdowns() {
    std::atomic<int> exits = 0;
    ShutdownDependencies deps;
    deps.unregister = [] { throw std::runtime_error("down"); };
    deps.kill = [] {};
    deps.archive = [](const std::string& reason) { return std::optional<std::string>(reason + ".gz"); };
    deps.schedule_exit = [&] { ++exits; };
    const auto shutdown = std::make_shared<SessionShutdown>(deps);
    const Tools tools("http://127.0.0.1:1", shutdown);
    const auto end = tools.ask("/v1/shutdown", R"("reason":"bye",)", "c-1", 5'000);
    check(end.state() == "succeeded" && end.data() == R"({"archived":"bye.gz"})" &&
              end.steps() == "unregister=failed(registry-unavailable) stop=succeeded flush=succeeded archive=succeeded report=succeeded",
          "each step of the end is told, and one that fails does not stop the rest: " + js::stringify(end.body));
    for (int i = 0; i < 200 && exits == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto again = tools.ask("/v1/shutdown", "", "c-2", 5'000);
    check(again.data() == R"({"archived":null,"already":true})" && again.steps().empty() && exits == 1, "a second end starts nothing: " + js::stringify(again.body));
}

}  // namespace

void work_chains() {
    services();
    submissions();
    {
        rt::JsScope js;
        worktrees();
    }
    shutdowns();
}

}  // namespace lictor::tests
