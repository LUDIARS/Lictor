// Domain: registry-link
// The whole way over real connections, with keys made on the spot: a Lictor's client, the link, an
// authority that gives out credentials, and a session registry.
#include "lictor/registry/registry_link.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/concordia.hpp"
#include "lictor/link/client.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"
#include "lictor/link/server.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_channel.hpp"
#include "link_fakes.hpp"
#include "delivery_fixture.hpp"
#include "link_folder.hpp"

using lictor::tests::check;
namespace reg = lictor::registry;
namespace wire = lictor::link;

namespace {

constexpr std::uint16_t kContract = 0x0900;
constexpr const char* kClientSecret = "throwaway-client-secret";

void operations() {
    const auto operation = [](const std::string& method, const std::string& path, const std::string& body = "{}") -> int {
        lictor::http::Request req;
        req.method = method;
        req.body = body;
        const auto call = reg::call_for(path, req);
        return call ? call->operation - kContract : 0;
    };
    check(operation("POST", "/v1/sessions") == 0x01 && operation("DELETE", "/v1/sessions/a") == 0x02 && operation("PATCH", "/v1/sessions/a") == 0x03 &&
              operation("PATCH", "/v1/sessions/a/working-targets") == 0x04 && operation("POST", "/v1/sessions/a/event") == 0x05 &&
              operation("POST", "/v1/stat/a") == 0x06 && operation("POST", "/v1/sessions/a/transcript-frame") == 0x07 &&
              operation("POST", "/v1/sessions/a/permission-request") == 0x08 && operation("POST", "/v1/sessions/a/pending-question") == 0x09 &&
              operation("POST", "/v1/sessions/a/answer-question") == 0x0a && operation("POST", "/v1/sessions/a/pending-question/7/resolve") == 0x0b &&
              operation("GET", "/v1/sessions/a/pending-tasks") == 0x0c && operation("POST", "/v1/sessions/a/session-end-done") == 0x0d &&
              operation("POST", "/v1/sessions/a/deliveries") == 0x0e && operation("POST", "/v1/sessions/a/launch-stage") == 0x0f,
          "every request about a session has its operation");
    check(operation("GET", "/v1/sessions/a/discord-channels") == 0 && operation("GET", "/v1/sessions") == 0 && operation("POST", "/v1/sessions/") == 0 &&
              operation("POST", "/v1/sessions/a/pending-question/x/resolve") == 0 && operation("POST", "/v1/sessions/a/pending-question//resolve") == 0 &&
              operation("POST", "/v1/chat") == 0,
          "nothing else has one");
}

// What the link wrote to its log.
class Log {
public:
    void operator()(const std::string& line) {
        const std::lock_guard lock(mu_);
        text_ += line + "\n";
    }
    std::string text() {
        const std::lock_guard lock(mu_);
        return text_;
    }

private:
    std::mutex mu_;
    std::string text_;
};

using Kind = lictor::ConcordiaError::Kind;

class Caller {
public:
    explicit Caller(const wire::LinkTarget& target) {
        lictor::http::mount(lictor::kRegistryBase, [this, target](const std::string& path, const lictor::http::Request& req) {
            auto response = wire::request_over_link(target, path, req);
            const std::lock_guard lock(mu_);
            answers_ += response.body;
            return response;
        });
        client = std::make_shared<lictor::ConcordiaClient>(lictor::load_concordia_config({{"LICTOR_REGISTRY_SERVICE", "registry"}}));
    }
    std::pair<int, std::optional<Kind>> failure(const std::string& method, const std::string& path) const {
        try {
            client->fetch_json(method, path, lictor::Json::object(), 3'000);
        } catch (const lictor::ConcordiaError& e) {
            return {e.status, e.kind};
        }
        return {0, std::nullopt};
    }
    std::string answers() {
        const std::lock_guard lock(mu_);
        return answers_;
    }
    std::shared_ptr<lictor::ConcordiaClient> client;

private:
    std::mutex mu_;
    std::string answers_;
};

constexpr const char* kEvent = "/v1/sessions/lictor-a/event";

void requests(Caller& caller, lictor::tests::FakeRegistry& registry) {
    lictor::ConcordiaSessionRegister body;
    body.id = "lictor-a";
    body.provider = "claude";
    body.metadata = lictor::Json::object({{"load", 0.5}});
    caller.client->register_session(body);
    check(caller.client->event("lictor-a", {}).at("load").as_number() == 0.5, "bodies and answers keep fractions");
    const auto seen = registry.take();
    check(seen.size() == 2 && seen[0].first == 0x01 && !seen[0].second.find("secret") && seen[1].second.at("session").as_string() == "lictor-a" &&
              seen[1].second.at("secret").as_string() == "0123456789abcdef",
          "the session and its secret travel with each request");
    check(caller.failure("POST", "/v1/sessions/lictor-a/answer-question") == std::pair{409, std::optional(Kind::rejected)}, "a refusal keeps its meaning");
    check(caller.failure("GET", "/v1/sessions/lictor-a/discord-channels") == std::pair{404, std::optional(Kind::rejected)}, "what it does not serve");
    check(caller.failure("POST", "/v1/stat/lictor-a").second == Kind::outcome_unknown, "a broken answer leaves the outcome open");
    // Far more than one frame of the connection holds, so it travels in parts both ways.
    const lictor::Json frame = lictor::Json::object({{"text", std::string(300'000, 'f') + "end"}});
    check(caller.client->fetch_json("POST", "/v1/sessions/lictor-a/transcript-frame", frame, 5'000) == frame, "a long body arrives whole, and so does a long answer");

    lictor::SessionPatch patch;
    patch.current_task = "fixture-monitor";
    caller.client->patch_session("lictor-a", patch);
    lictor::ConcordiaEventPayload event;
    event.kind = "lictor.inject.dropped";
    event.payload = lictor::Json::object({{"stage","delivery"},{"reason","duplicate_delivery"},{"event_type","session.inject"}});
    const auto reply = caller.client->event("lictor-a", event);
    const auto calls = registry.take();
    const auto observed = [&](std::uint16_t op, const lictor::Json& expected) {
        return std::ranges::any_of(calls, [&](const auto& call) {
            return call.first == op && call.second.at("session") == lictor::Json("lictor-a") &&
                   lictor::js::parse(call.second.at("body").as_string()) == expected;
        });
    };
    check(observed(3, patch.to_json()) && observed(5, event.to_json()) && reply.at("ok") == lictor::Json(true),
          "session status and event round trip over the pipe and WSS");

    lictor::tests::DeliveryFixture store;
    for (int pass = 0; pass != 3; ++pass) {
        lictor::DeliveryGuard guard;
        if (pass != 0) {
            guard.ledger = store.path;
            guard.lookup = [](const std::string&) { return lictor::tests::fixture_permit("lictor-a","claude","delivery-1","fixture"); };
        }
        std::vector<std::string> got, dropped;
        lictor::SessionEventRelayOptions opts;
        opts.on_drop = [&](const lictor::InjectDrop& drop) { dropped.push_back(drop.reason); };
        auto channel = lictor::open_session_channel(*caller.client, "lictor-a", std::nullopt, opts, guard);
        channel.attach({[&](const lictor::Json& m) { got.push_back(m.at("type").as_string()); }, [] {}});
        check(channel.wait_until_open(5'000), "the channel opens");
        for (int i = 0; i < 300 && (got.empty() || got.back() != "permission.answered"); ++i) lictor::rt::sleep_ms(10);
        channel.close();
        std::vector<std::string> expected{"hello","chat"};
        if (pass == 1) expected.push_back("session.inject");
        expected.push_back("permission.answered");
        check(got == expected, "observation survives refusal; input handed over on authorized first delivery only");
        std::vector<std::string> reasons{"input_not_authorized"};
        if (pass != 1) reasons.push_back(pass == 0 ? "input_not_authorized" : "duplicate_delivery");
        reasons.push_back(pass == 0 ? "input_not_authorized" : "duplicate_delivery");
        check(dropped == reasons, "unapproved, foreign and replayed inputs are reported");
    }
}

void credentials(const Caller& caller, lictor::tests::FakeAuthority& authority) {
    check(authority.issued().size() == 1, "one credential serves every request");
    authority.expire();
    check(caller.failure("POST", kEvent).first == 0 && authority.issued().size() == 2, "a refused credential is replaced and the request asked again");
    authority.expire();
    check(caller.failure("POST", kEvent) == std::pair{401, std::optional(Kind::rejected)} && authority.issued().size() == 2, "but not over and over");
}

}  // namespace

int main() {
    {
        const lictor::rt::JsScope js;
        operations();
        const lictor::tests::Keys own = lictor::tests::make_keys();
        const lictor::tests::Keys registry_keys = lictor::tests::make_keys();
        lictor::tests::FakeAuthority authority(own, registry_keys, "lictor-id", kClientSecret);
        lictor::tests::FakeRegistry registry(registry_keys, own, authority);
        const lictor::tests::Folder folder;
        Log log;
        const auto options = [&] {
            return reg::RegistryOptions{.service = "registry",
                                        .url = registry.url(),
                                        .authority = {.service = "cernere", .url = authority.url(), .keys = {authority.identity.fingerprint}},
                                        .client_id = "lictor-id",
                                        .client_secret = kClientSecret,
                                        .private_key_pem = own.private_key,
                                        .log = std::ref(log)};
        };
        {
            auto broken = options();
            broken.private_key_pem = "no key";
            std::string said;
            try {
                const reg::RegistryLink never(std::move(broken));
            } catch (const reg::RegistryConfigError& e) {
                said = e.what();
            }
            check(said == "the key is not an Ed25519 private key", "an unusable key");
        }
        auto carried = std::make_unique<reg::RegistryLink>(options());
        check(carried->fingerprint() == own.fingerprint, "the fingerprint to register");
        const std::string account = wire::own_account();
        bool denied = false;
        try {
            (void)wire::load_link_target({{lictor::kRegistryServiceEnv, "registry"}, {"LICTOR_REGISTRY_LINK_ACCOUNT",account}});
        } catch (const wire::LinkError&) { denied = true; }
        check(denied, "production link configuration rejects a shared account");
        wire::LinkServer server(wire::listen_on(folder.pipe(), account),
                                {.client = account,
                                 .registry = "registry",
                                 .carry = [&](const std::string& path, const lictor::http::Request& req) { return carried->request(path, req); },
                                 .log = std::ref(log)});
        Caller caller({.registry = "registry", .pipe = folder.pipe(), .account = account});
        // The list of the authority names the registry's key, so nothing goes out before it is there.
        for (int i = 0; i < 300 && authority.sessions() == 0; ++i) lictor::rt::sleep_ms(10);
        requests(caller, registry);
        credentials(caller, authority);
        check(authority.sessions() == 1, "one session with the authority for all of it");

        authority.list_registry(false);
        lictor::rt::sleep_ms(300);
        check(caller.failure("POST", kEvent).second == Kind::unavailable, "a registry that left the list is not spoken to");
        authority.list_registry(true);
        for (int i = 0; i < 100 && caller.failure("POST", kEvent).second == Kind::unavailable; ++i) lictor::rt::sleep_ms(50);
        check(caller.failure("POST", kEvent).second != Kind::unavailable, "it is again once it is back");

        registry.stop();
        lictor::rt::sleep_ms(200);
        check(caller.failure("POST", kEvent).second == Kind::unavailable, "a stopped registry has done nothing");
        const std::string said = log.text() + caller.answers();
        bool leaked = said.contains(kClientSecret) || said.contains("own-token");
        for (const auto& token : authority.issued()) leaked = leaked || said.contains(token);
        for (const auto& line : lictor::str::split(own.private_key, "\n")) leaked = leaked || (line.size() > 8 && said.contains(line));
        check(!leaked, "neither the log nor an answer holds the key, the secret or a credential");
        carried->stop();
        server.stop();
        lictor::http::mount(lictor::kRegistryBase, {});
    }
    if (lictor::tests::g_failures == 0) std::puts("SFPC4_OBSERVATION_VERIFIED");
    std::printf("%d checks, %d failures\n", lictor::tests::g_checks.load(), lictor::tests::g_failures.load());
    lictor::rt::exit_process(lictor::tests::g_failures == 0 ? 0 : 1);
}
