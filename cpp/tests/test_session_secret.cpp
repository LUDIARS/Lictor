// Domain: session-coordination
// tests/session-secret.test.ts for the C++ port. The credentials are made at
// run time: nothing that looks like a secret is written in this file.
#include "test_session_secret.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/ask_question_relay.hpp"
#include "lictor/collaboration_transport.hpp"
#include "lictor/concordia.hpp"
#include "lictor/implementation_bind.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_secret.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/transcript_sink.hpp"
#include "portus/http.hpp"
#include "portus/net.hpp"

namespace lictor::tests {

namespace {

std::string credential() { return str::uuid() + str::uuid(); }

void set_env(const std::string& key, const std::string& value) {
#ifdef _WIN32
    ::_putenv_s(key.c_str(), value.c_str());
#else
    ::setenv(key.c_str(), value.c_str(), 1);
#endif
}

struct Seen {
    std::string method;
    std::string path;
    std::string session_id;
    std::string secret;
    std::string stamp;
    std::string body;
};

// Concordia on a loopback port: records every request, answers from `reply`.
class FakeConcordia {
public:
    using Answer = std::function<portus::Reply(const Seen&)>;

    explicit FakeConcordia(Answer answer) : answer_(std::move(answer)) {
        portus::HttpServerOptions options;
        const portus::Handler h = [this](portus::RequestContext& rc) -> portus::Reply {
            Seen seen{rc.method,
                      rc.path,
                      rc.headers.get(kSessionIdHeader),
                      rc.headers.get(kSessionSecretHeader),
                      rc.headers.get(kOwnerStampHeader),
                      rc.body};
            {
                std::lock_guard lock(mu_);
                seen_.push_back(seen);
            }
            return answer_(seen);
        };
        for (const char* method : {"GET", "POST", "PATCH", "DELETE"}) {
            std::string pattern;
            for (int depth = 1; depth <= 6; ++depth) {
                pattern += "/{p" + std::to_string(depth) + "}";
                options.routes.emplace_back(method, pattern, h);
            }
        }
        server_ = std::make_unique<portus::HttpServer>(rt::loop(), std::move(options));
        config.host = "127.0.0.1";
        config.port = server_->listen(0, "127.0.0.1");
        config.base_url = "http://127.0.0.1:" + std::to_string(config.port);
    }
    ~FakeConcordia() { server_->close(); }

    std::vector<Seen> take() {
        std::lock_guard lock(mu_);
        return std::exchange(seen_, {});
    }

    ConcordiaConfig config;

private:
    std::mutex mu_;
    std::vector<Seen> seen_;
    Answer answer_;
    std::unique_ptr<portus::HttpServer> server_;
};

portus::Reply json_reply(int status, const std::string& body) {
    return portus::Reply(status, body, {{"content-type", "application/json"}});
}

ConcordiaSessionRegister registration(const std::string& id, Json metadata) {
    ConcordiaSessionRegister reg;
    reg.id = id;
    reg.provider = "claude-code";
    reg.repo_path = "/repo";
    reg.host = "host";
    reg.metadata = std::move(metadata);
    return reg;
}

portus::FetchResponse post(const std::string& url, const std::string& body) {
    portus::FetchRequest req;
    req.method = "POST";
    req.headers.push_back({"content-type", "application/json"});
    req.body = body;
    return portus::fetch(url, req);
}

std::string message_of(const std::function<void()>& fn) {
    try {
        fn();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

}  // namespace

void session_secret_values() {
    const std::string stamp = credential();

    proc::Env env{{kOwnerStampEnv, "  " + stamp + "  "}, {"Concordia_Owner_Stamp", "short"}, {"PATH", "/usr/bin"}};
    check(!strip_owner_stamp_env(env).contains(kOwnerStampEnv) && env.contains(kOwnerStampEnv),
          "strip returns a copy without the stamp");
    check(take_owner_stamp(env) == stamp, "the stamp is taken trimmed");
    check(env == proc::Env{{"PATH", "/usr/bin"}}, "every case variant leaves the env, the rest stays");
    check(!take_owner_stamp(env), "a second take finds nothing");

    const std::array<std::string, 4> invalid = {"", "   ", std::string(kOwnerStampMinLength - 1, 'x'),
                                                stamp + "\n" + stamp};
    for (const auto& value : invalid) {
        proc::Env e{{"concordia_owner_stamp", value}};
        check(!take_owner_stamp(e) && e.empty(), "an invalid stamp is dropped but still leaves the env");
    }

    set_env(kOwnerStampEnv, stamp);
    check(take_owner_stamp_from_process() == stamp, "the stamp is read from this process");
    check(!proc::current_env().contains(kOwnerStampEnv), "a child started now does not inherit the stamp");

    check(build_register_headers(Json::object(), stamp) == http::Headers{{kOwnerStampHeader, stamp}},
          "a direct launch sends the stamp");
    check(build_register_headers(Json::object({{"concordia_spawn_id", "s"}}), stamp).empty(),
          "a launch by Concordia never sends the stamp");
    check(build_register_headers(std::nullopt, std::nullopt).empty(), "no stamp, no header");

    check(build_session_auth_headers("lictor-a", stamp) ==
              http::Headers{{kSessionIdHeader, "lictor-a"}, {kSessionSecretHeader, stamp}},
          "id and secret are sent as a pair");
    check(build_session_auth_headers("lictor-a", std::nullopt).empty() &&
              build_session_auth_headers("lictor-a", "  ").empty() &&
              build_session_auth_headers(std::nullopt, stamp).empty() &&
              build_session_auth_headers("lictor-a", stamp + "\r\n").empty(),
          "half a pair is not sent");

    check(redact_secrets("a " + stamp + " b " + stamp, std::array<std::optional<std::string>, 2>{std::nullopt, stamp}) ==
              "a [REDACTED] b [REDACTED]",
          "every occurrence is redacted");
}

void session_secret_requests() {
    const std::string secret = credential();
    const std::string stamp = credential();
    FakeConcordia concordia([&](const Seen& s) {
        if (s.path == "/v1/sessions") return json_reply(200, R"({"persona":null,"session_secret":")" + secret + "\"}");
        if (s.path == "/v1/chat") return json_reply(500, std::string(190, 'x') + secret);
        if (s.path == "/v1/cloud-work/runs") return json_reply(409, R"({"error":"echo )" + secret + "\"}");
        if (s.path == "/v1/taskflow/tasks") return json_reply(502, "not json " + secret);
        return json_reply(200, R"({"ok":true,"persisted":true,"question_id":7})");
    });
    const std::string& base = concordia.config.base_url;
    const std::string id = "lictor-sec-1";
    const auto client = std::make_shared<ConcordiaClient>(concordia.config);
    const auto headers = [client] { return client->session_auth_headers(); };

    {
        rt::JsScope js;
        client->register_session(registration(id, Json::object({{"wrapped_by", "lictor"}})), stamp);
        ConcordiaClient spawned(concordia.config);
        spawned.register_session(registration("lictor-spawned", Json::object({{"concordia_spawn_id", "run"}})), stamp);
    }
    auto seen = concordia.take();
    check(seen.size() == 2 && seen[0].stamp == stamp && seen[0].secret.empty(), "register sends the stamp");
    check(seen[1].stamp.empty(), "a spawned session registers without the stamp");
    check(std::none_of(seen.begin(), seen.end(), [&](const Seen& s) { return s.body.contains(stamp); }),
          "the stamp is never in the body");

    // Every way a session talks to Concordia carries the pair.
    {
        rt::JsScope js;
        client->patch_session(id, SessionPatch{});
        client->bind_implementation(id, "/repo", "task");
        client->submit_direct_local_pr(id, "/repo", std::nullopt);
        create_collaboration_transport(base, {}, headers)->send("/v1/collab", Json::object(), AbortFlag{});
        PendingQuestion question;
        question.question = "q";
        check(post_pending_question(base, id, question, headers()) == 7, "the question is registered");
        AnswerQuestionBody answer;
        answer.question_id = 7;
        answer.other_text = "a";
        check(post_answer_question(base, id, answer, headers()) == AnswerPost::accepted, "the answer is accepted");
        post_resolve_question(base, id, 7, headers());
        OrderedTranscriptSinkOptions sink;
        sink.base_url = base;
        sink.session_id = id;
        sink.get_headers = headers;
        check(OrderedTranscriptSink(std::move(sink)).post("text", Json::object()).get().persisted, "the frame is kept");
    }
    seen = concordia.take();
    check(seen.size() == 8, "one request each: " + std::to_string(seen.size()));
    for (const auto& s : seen)
        check(s.session_id == id && s.secret == secret && !s.body.contains(secret), "pair in the headers only: " + s.path);

    // An upstream that echoes the secret must not leak it, whole or cut in half.
    {
        rt::JsScope js;
        const std::string chat = message_of([&] { client->chat({}); });
        check(chat.contains("HTTP 500") && !chat.contains(secret.substr(0, 8)), "an error text is redacted: " + chat);
        check(client->session_auth_headers("lictor-other").empty(), "no pair for another session");
    }

    // An older Concordia issues no secret: everything works as before.
    {
        FakeConcordia old([](const Seen&) { return json_reply(200, R"({"persona":null})"); });
        rt::JsScope js;
        ConcordiaClient plain(old.config);
        plain.register_session(registration("lictor-old", Json::object()));
        plain.patch_session("lictor-old", SessionPatch{});
        const auto requests = old.take();
        check(requests.size() == 2 && requests[1].secret.empty() && requests[1].session_id.empty(),
              "no secret, no session headers");
    }

    // The sidecar's relay routes.
    auto ctx = std::make_shared<SidecarContext>();
    const auto sidecar = start_sidecar(ctx);
    const std::string local = "http://127.0.0.1:" + std::to_string(sidecar->port);
    for (const char* path : {"/v1/delegation/invoke", "/v1/cloud-work/runs", "/v1/taskflow/tasks"})
        check(post(local + path, "{}").status == 503, std::string("503 without Concordia: ") + path);
    {
        rt::JsScope js;
        ctx->concordia = client;
        ctx->session_id = id;
        ctx->meta.session_id = id;
    }
    concordia.take();
    check(post(local + "/v1/delegation/invoke", "[]").status == 400, "the body must be an object");
    check(post(local + "/v1/delegation/invoke", R"({"call_name":"n","parent_session_id":"forged"})").status == 200,
          "the upstream answer is passed on");
    seen = concordia.take();
    check(seen.size() == 1 && seen[0].secret == secret &&
              seen[0].body == R"({"call_name":"n","parent_session_id":")" + id + "\"}",
          "a forged session id is overwritten: " + (seen.empty() ? std::string() : seen[0].body));
    const auto conflict = post(local + "/v1/cloud-work/runs", "{}");
    check(conflict.status == 409 && conflict.body == R"({"error":"echo [REDACTED]"})", "status passed on, secret redacted");
    const auto broken = post(local + "/v1/taskflow/tasks", "{}");
    check(broken.status == 502 && broken.body == R"({"error":"not json [REDACTED]"})", "a non-JSON answer is wrapped");
    for (const char* path : {"/v1/meta", "/v1/concordia/session"}) {
        const auto r = portus::fetch(local + path);
        check(r.status == 200 && !r.body.contains(secret) && !r.body.contains(stamp), std::string("no secret in ") + path);
    }
    sidecar->close();
}

}  // namespace lictor::tests
