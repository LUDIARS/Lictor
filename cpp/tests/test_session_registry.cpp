// Domain: session-coordination
#include "test_session_registry.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "check.hpp"
#include "delivery_fixture.hpp"
#include "lictor/concordia.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/provider.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"
#include "lictor/transcript_sink.hpp"
#include "lictor/session_channel.hpp"
#include "lictor/session_secret.hpp"
#include "portus/http.hpp"

namespace lictor::tests {

namespace {

constexpr const char* kSecret = "0123456789abcdef0123456789abcdef";

bool has_secret(const http::Headers& headers) {
    for (const auto& [name, value] : headers) {
        if (name == kSessionSecretHeader || value == kSecret) return true;
    }
    return false;
}

// Plays a registry behind kRegistryBase, and keeps what reached it.
class FakeRegistry {
public:
    FakeRegistry() {
        http::mount(kRegistryBase, [this](const std::string& path, const http::Request& req) { return on(path, req); });
    }
    ~FakeRegistry() { http::mount(kRegistryBase, {}); }

    struct Seen {
        std::string call;
        http::Headers headers;
        std::string body;
    };
    std::vector<Seen> take() {
        std::lock_guard lock(mu_);
        return std::exchange(seen_, {});
    }
    // What the next delivery requests are answered with; when none is left, an empty batch.
    void answer_deliveries(std::vector<http::Response> answers) {
        std::lock_guard lock(mu_);
        deliveries_ = std::move(answers);
    }

private:
    http::Response on(const std::string& path, const http::Request& req) {
        check(!rt::holds_js_lock(), "a transport runs without the js lock");
        std::unique_lock lock(mu_);
        seen_.push_back({req.method + " " + path, req.headers, req.body.value_or("")});
        if (path == "/v1/sessions") {
            const auto id = js::parse(*req.body).value().at("id");
            return {200, js::stringify(Json::object({{"session", Json::object({{"id", id}})}, {"session_secret",kSecret}})), {}};
        }
        if (path.ends_with("/transcript-frame")) return {200, R"({"persisted":true})", {}};
        if (!path.ends_with("/deliveries")) return {200, R"({"ok":true})", {}};
        if (deliveries_.empty()) {
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return {200, R"({"seq":0,"messages":[]})", {}};
        }
        http::Response next = std::move(deliveries_.front());
        deliveries_.erase(deliveries_.begin());
        return next;
    }

    std::mutex mu_;
    std::vector<Seen> seen_;
    std::vector<http::Response> deliveries_;
};

void settings() {
    const auto today = load_concordia_config(proc::Env{});
    check(today.registry_url.empty() && today.session_url() == today.base_url, "sessions are registered at Concordia unless told otherwise");
    const auto split = load_concordia_config(proc::Env{{kRegistryServiceEnv, "registry-code"}});
    check(split.session_url() == kRegistryBase && split.base_url == today.base_url, "a registry takes over the sessions only");
}

void without_a_transport() {
    ConcordiaConfig cfg;
    cfg.registry_url = kRegistryBase;
    ConcordiaClient client(cfg);
    bool unavailable = false;
    try {
        client.stat("s", Json::object());
    } catch (const ConcordiaError& e) {
        unavailable = e.kind == ConcordiaError::Kind::unavailable;
    }
    check(unavailable, "a build without the link says that nothing was sent");
}

void registration_refusals() {
    ConcordiaConfig cfg;
    cfg.registry_url = kRegistryBase;
    ConcordiaClient client(cfg);
    ConcordiaSessionRegister reg;
    reg.id = "registered";
    reg.provider = "antigravity-cli";
    for (const auto* bad : {R"({"session":{"id":"other"},"session_secret":"fixture"})",
                            R"({"session":{"id":"registered","provider":"other"},"session_secret":"fixture"})",
                            R"({"session":{"id":"registered"}})"}) {
        http::mount(kRegistryBase, [bad](const std::string&, const http::Request&) {
            return http::Response{200,bad,{}};
        });
        bool refused = false;
        try { client.register_session(reg); }
        catch (const ConcordiaError& error) { refused = error.kind == ConcordiaError::Kind::outcome_unknown; }
        check(refused && client.session_auth_headers().empty(), "unconfirmed registration cannot open a channel");
        http::mount(kRegistryBase, {});
    }
    FakeRegistry registry;
    client.register_session(reg);
    bool rejected = false;
    try { (void)open_session_channel(client,"other",std::nullopt,{}); }
    catch (const ConcordiaError& error) { rejected = error.kind == ConcordiaError::Kind::rejected; }
    check(rejected, "a different session cannot borrow the registered credentials");
    auto previous = client.registered_provider(reg.id);
    client.register_session(reg);
    check(previous.expired(), "a new registration invalidates the old channel");
    auto current = client.registered_provider(reg.id);
    client.unregister(reg.id);
    check(current.expired(), "unregister invalidates the channel");
}

void routing() {
    FakeRegistry registry;
    std::mutex mu;
    std::vector<std::pair<std::string, bool>> at_concordia;  // path, whether it carried the secret
    portus::HttpServerOptions options;
    for (const char* path : {"/v1/testing/release", "/v1/implementation-tools/review", "/v1/implementation-tools/bind", "/v1/taskflow/tasks"}) {
        options.routes.emplace_back("POST", path, [&](portus::RequestContext& rc) {
            std::lock_guard lock(mu);
            at_concordia.emplace_back(rc.path, rc.headers.find(kSessionSecretHeader) != nullptr);
            return portus::Reply(200, "{}");
        });
    }
    portus::HttpServer concordia(rt::loop(), std::move(options));
    ConcordiaConfig cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(concordia.listen(0, "127.0.0.1"));
    cfg.registry_url = kRegistryBase;
    ConcordiaClient client(cfg);

    ConcordiaSessionRegister reg;
    reg.id = "lictor-a";
    reg.provider = "claude";
    reg.repo_path = "/work";
    reg.host = "pc";
    client.register_session(reg, std::string(40, 'o'));
    client.event("lictor-a", {});
    client.stat("lictor-a", Json::object());
    const auto seen = registry.take();
    check(seen.size() == 3 && seen[0].call == "POST /v1/sessions" && seen[0].headers.empty(), "the owner stamp stays home");
    check(seen[1].call == "POST /v1/sessions/lictor-a/event" && has_secret(seen[1].headers) && seen[2].call == "POST /v1/stat/lictor-a" &&
              has_secret(seen[2].headers),
          "the session's own requests go to the registry");

    client.testing_release("lictor-a", "Rv");
    client.submit_implementation_review("lictor-a");
    client.bind_implementation("lictor-a", "/work", "task");
    client.proxy_taskflow_task("lictor-a", Json::object());
    check(registry.take().empty(), "Concordia's own work does not");
    std::lock_guard lock(mu);
    check(at_concordia.size() == 4, "it goes to Concordia");
    for (const auto& [path, secret] : at_concordia) check(!secret, "Concordia never sees the registry's secret: " + path);
    concordia.close();
}

void deliveries() {
    FakeRegistry registry;
    ConcordiaConfig cfg;
    cfg.registry_url = kRegistryBase;
    ConcordiaClient client(cfg);
    ConcordiaSessionRegister reg;
    reg.id = "lictor-a";
    client.register_session(reg);
    registry.answer_deliveries({
        {200, R"({"seq":0,"messages":[]})", {}},
        {200, R"({"seq":2,"messages":["{\"type\":\"chat\",\"n\":1}","{broken"]})", {}},
        {200, R"({"seq":2,"messages":["{\"type\":\"chat\",\"n\":1}"]})", {}},
        {200, R"({"seq":1,"messages":["{\"type\":\"chat\",\"n\":0}"]})", {}},
        {503, "", {}},
        {200, R"({"seq":2,"messages":[]})", {}},
        {200, R"({"seq":3,"messages":["{\"type\":\"chat\",\"n\":2}"]})", {}},
        {404, R"({"error":"not_found"})", {}},
    });
    SessionChannel channel = open_session_channel(client, "lictor-a", std::nullopt, {});
    std::vector<std::string> got;
    channel.attach({[&](const Json& m) { got.push_back(js::stringify(m)); }, [&] { got.emplace_back("disconnected"); }});
    check(channel.wait_until_open(2'000), "the channel opens with the first answer");
    for (int i = 0; i < 800 && got.size() < 6; ++i) rt::sleep_ms(10);
    const std::string hello = R"({"type":"hello","session_id":"lictor-a","registered":true})";
    check(got == std::vector<std::string>{hello, R"({"type":"chat","n":1})", "disconnected", hello, R"({"type":"chat","n":2})", "disconnected"},
          "every message once, in order, across a lost connection and numbers that come back");
    std::vector<std::string> asked;
    for (const auto& s : registry.take()) {
        if (s.call.ends_with("/deliveries")) asked.push_back(s.body);
    }
    check(asked.size() == 8 && asked[1] == R"({"after":0,"wait_ms":10000})" && asked[2] == R"({"after":2,"wait_ms":10000})" &&
              asked[4] == R"({"after":2,"wait_ms":10000})" && asked[5] == R"({"after":2,"wait_ms":0})" &&
              asked[7] == R"({"after":3,"wait_ms":10000})",
          "each request says what has arrived; an ended session is not asked about again");
    check(!channel.wait_until_open(0), "and the channel stays closed");
    channel.close();
}

// Actual registry client, delivery relay, reactor, provider submission and ordered
// sink. The terminal and assistant text are fixtures, not a live model or Cloud.
void delegated_turns(const std::string& provider, const std::string& expected) {
    const auto* config = get_provider(provider);
    check(config && config->concordia_provider == expected, "registered provider: " + provider);
    if (!config) return;
    FakeRegistry registry;
    ConcordiaConfig cfg;
    cfg.registry_url = kRegistryBase;
    ConcordiaClient client(cfg);
    ConcordiaSessionRegister reg;
    reg.id = "fixture-" + provider;
    reg.provider = config->concordia_provider;
    client.register_session(reg);

    OrderedTranscriptSinkOptions options;
    options.base_url = kRegistryBase;
    options.session_id = reg.id;
    options.get_headers = [&] { return client.session_auth_headers(); };
    OrderedTranscriptSink sink(std::move(options));
    struct Capture {
        std::mutex mutex;
        std::string keys;
        std::string snapshot() {
            const std::lock_guard lock(mutex);
            return keys;
        }
    };
    auto written = std::make_shared<Capture>();
    ReactorContext context;
    context.own_session_id = reg.id;
    context.on_inject = [config, written](const auto& text, const auto&) {
        config->submit_inject([written](const auto& data) { const std::lock_guard lock(written->mutex); written->keys.append(data); }, sanitize_key_seq(text));
    };
    DeliveryFixture fixture;
    int denied = 0;
    SessionEventRelayOptions opts;
    opts.on_drop = [&](const InjectDrop&) { ++denied; };
    DeliveryGuard guard{fixture.path, [&](const std::string& id) -> std::optional<DeliveryPermit> {
        if (id != "d1" && id != "d2") return {};
        return fixture_permit(reg.id, expected, id, id == "d1" ? "first" : "follow-up");
    }};
    auto channel = open_session_channel(client, reg.id, std::nullopt, opts, guard);
    channel.attach({[&](const Json& m) {
        if (m.at("type") == Json("session.inject")) react_to_event(m, context);
    }, [] {}});
    check(channel.wait_until_open(2000), "fixture channel opens: " + provider);
    std::string expected_keys;
    for (int i = 0; i < 2; ++i) {
        const std::string text = i == 0 ? "first" : "follow-up";
        const auto event = fixture_input(fixture_permit(reg.id, expected, i == 0 ? "d1" : "d2", text));
        auto other = event;
        other.set("target_session_id", "other");
        auto wrong = event;
        wrong.set("conversation_id","d9712613-5397-4b78-b0e0-b76240642bc8");
        const auto batch = Json::object({{"seq",i+1},{"messages",Json::array({js::stringify(other),js::stringify(wrong),
                                                js::stringify(event),js::stringify(event)})}});
        registry.answer_deliveries({{200, js::stringify(batch), {}}});
        expected_keys += text + "\r";
        for (int j = 0; j < 200 && written->snapshot().size() < expected_keys.size(); ++j) rt::sleep_ms(10);
        check(written->snapshot() == expected_keys, "only the addressed turn reaches the terminal: " + provider);
        const auto result = sink.post("text", Json::object({{"role","assistant"},{"text","fixture-"+text}}), {true}).get();
        check(result.persisted && result.seq == i, "synthetic reply acknowledged in order: " + provider);
        SessionPatch patch;
        patch.current_task = text;
        client.patch_session(reg.id, patch);
    }
    channel.close();
    sink.flush();
    check(denied == 6, "foreign targets, other conversations and replays refused: " + provider);
    int registrations = 0, replies = 0, updates = 0;
    for (const auto& seen : registry.take()) {
        const auto body = js::parse(seen.body);
        if (seen.call == "POST /v1/sessions") {
            check(body && body->at("id") == Json(reg.id) && body->at("provider") == Json(expected), "registration identity");
            ++registrations;
            continue;
        }
        check(has_secret(seen.headers), "registry authentication retained");
        if (seen.call == "POST /v1/sessions/" + reg.id + "/transcript-frame") {
            check(body && body->at("seq") == Json(replies) && body->at("payload").at("role") == Json("assistant") &&
                  body->at("payload").at("text") == Json(replies == 0 ? "fixture-first" : "fixture-follow-up"), "reply content");
            ++replies;
        }
        if (seen.call == "PATCH /v1/sessions/" + reg.id) {
            check(body && body->at("current_task") == Json(updates == 0 ? "first" : "follow-up"), "task update");
            ++updates;
        }
    }
    check(registrations == 1 && replies == 2 && updates == 2, "both turns and task updates returned: " + provider);
}

}  // namespace

void session_registry_routing() {
    const rt::JsScope js;
    settings();
    without_a_transport();
    registration_refusals();
    routing();
    deliveries();
    delegated_turns("agy", "antigravity-cli");
    delegated_turns("codex", "codex-cli");
}

}  // namespace lictor::tests
