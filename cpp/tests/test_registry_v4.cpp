// Domain: registry-link
// Linux: fork BEFORE either Node starts. Only ephemeral endpoint coordinates cross
// the setup pipe. RegistryLink and the fixture communicate over real v4 mTLS/WSS.
#include "lictor/registry/registry_link.hpp"
#include "lictor/session_secret.hpp"
#include "link_fakes.hpp"
#include "delivery_fixture.hpp"
#include "lictor/concordia_types.hpp"

#include <portus/cbor.hpp>
#include <portus/service_frame.hpp>
#include <portus/tls_mutual.hpp>
#include <portus/tcp_conn.hpp>
#include <mutex>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <string>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace lictor::tests;
using portus::Json;
using Kind = portus::ServiceFrameKind;
namespace reg = lictor::registry;
constexpr auto session = "fixture";
constexpr auto synthetic = "test-only";
// SSL_R_TLSV1_ALERT_NO_APPLICATION_PROTOCOL has no name before OpenSSL 3.2; the number is the same.
constexpr int kNoApplicationProtocol = SSL_AD_REASON_OFFSET + SSL_AD_NO_APPLICATION_PROTOCOL;
struct Route {
    const char *id;
    const char *method;
    const char *path;
};
constexpr Route routes[] = {{"0901", "POST", "/v1/sessions"},
                            {"0902", "DELETE", "/v1/sessions/fixture"},
                            {"0903", "PATCH", "/v1/sessions/fixture"},
                            {"0904", "PATCH", "/v1/sessions/fixture/working-targets"},
                            {"0905", "POST", "/v1/sessions/fixture/event"},
                            {"0906", "POST", "/v1/stat/fixture"},
                            {"0907", "POST", "/v1/sessions/fixture/transcript-frame"},
                            {"0908", "POST", "/v1/sessions/fixture/permission-request"},
                            {"0909", "POST", "/v1/sessions/fixture/pending-question"},
                            {"090a", "POST", "/v1/sessions/fixture/answer-question"},
                            {"090b", "POST", "/v1/sessions/fixture/pending-question/7/resolve"},
                            {"090c", "GET", "/v1/sessions/fixture/pending-tasks"},
                            {"090d", "POST", "/v1/sessions/fixture/session-end-done"},
                            {"090e", "POST", "/v1/sessions/fixture/deliveries"},
                            {"090f", "POST", "/v1/sessions/fixture/launch-stage"}};

struct Refusal {
    const char *id;
    int status;
    const char *word;
};
constexpr Refusal errors[] = {{"0901", 400, "invalid"},    {"0902", 401, "unauthenticated"}, {"0903", 400, "invalid"},
                              {"0904", 404, "not_found"},  {"0905", 409, "conflict"},        {"0906", 429, "busy"},
                              {"0907", 503, "unavailable"}};

std::string payload(int n) {
    if (n == 3) {
        lictor::SessionPatch patch;
        patch.current_task = "fixture-monitor";
        return lictor::js::stringify(patch.to_json());
    }
    if (n == 5) {
        lictor::ConcordiaEventPayload event;
        event.kind = "lictor.inject.dropped";
        event.payload = Json::object({{"stage", "delivery"}, {"reason", "duplicate_delivery"}, {"event_type", "session.inject"}});
        return lictor::js::stringify(event.to_json());
    }
    if (n == 14)
        return R"({"after":6,"wait_ms":10})";
    if (n == 7)
        return "{\"text\":\"" + std::string(300'000, 'f') + "end\"}";
    return "{\"probe\":" + std::to_string(n) + "}";
}

lictor::http::Request request(int n) {
    lictor::http::Request req;
    req.method = routes[n - 1].method;
    req.timeout_ms = 5000;
    req.headers = {
        {lictor::kSessionIdHeader, session}, {lictor::kSessionSecretHeader, synthetic}, {lictor::kOwnerStampHeader, "must-not-cross"}};
    req.body = payload(n);
    return req;
}

bool received(int n, const celeritas::Request &r) {
    const auto &p = r.params;
    if (r.operation != 0x0900 + n || r.contract_version != 1 || r.caller.service != "lictor" || !p.is_object())
        return false;
    if (n != 1 && (p.at("session").as_string() != session || p.at("secret").as_string() != synthetic))
        return false;
    if (n == 11)
        return p.members().size() == 3 && p.at("question").as_number() == 7;
    if (n == 14)
        return p.members().size() == 4 && p.at("after").as_number() == 6 && p.at("waitMs").as_number() == 10;
    return p.members().size() == (n == 1 ? 1U : 3U) && p.at("body").as_string() == payload(n);
}

std::string answer(int n) { return n == 7 ? payload(n) : "{\"ack\":" + std::to_string(n) + "}"; }

struct Case {
    std::string name;
    int n = 5;
    int error = 0;
    bool request_only = false;
};

bool client(const Case &c, const Keys &own, int fd) {
    char url[128]{}, auth[128]{}, pin[128]{};
    FILE *input = fdopen(fd, "r");
    if (!input || std::fscanf(input, "%127s %127s %127s", url, auth, pin) != 3)
        return false;
    std::fclose(input);
    std::atomic<bool> ready{false}, failed{false};
    const bool invalid = c.name == "request.invalid-auth";
    reg::RegistryLink link({.service = "registry",
                            .url = url,
                            .authority = {"cernere", auth, {pin}},
                            .client_id = "fixture",
                            .client_secret = invalid ? "invalid" : synthetic,
                            .private_key_pem = own.private_key,
                            .log = [&](const std::string &message) {
                                if (message == "service session: open")
                                    ready = true;
                                if (message.starts_with("service session: cannot open:"))
                                    failed = true;
                            }});
    for (int i = 0; i < 500 && !ready && !failed; ++i)
        std::this_thread::sleep_for(10ms);
    if (invalid)
        return failed && !ready;
    if (!ready)
        return false;
    if (c.name == "request.unknown") {
        const auto refused = [&](const std::string &path) {
            const auto result = link.request(path, request(11));
            const auto body = lictor::js::parse(result.body);
            return result.status == 404 && body && body->at("error") == Json("not_served");
        };
        return refused("/v1/unknown") && refused("/v1/sessions/fixture/pending-question/999999999999999999999999/resolve");
    }
    const auto ask = [&](int n) { return link.request(routes[n - 1].path, request(n)); };
    if (c.name == "both.reconnect") {
        try {
            (void)ask(5);
            return false;
        } catch (const lictor::http::NetworkError &e) {
            if (!e.maybe_sent)
                return false;
        }
        for (int i = 0; i < 30; ++i) {
            try {
                return ask(3).body == answer(3);
            } catch (const lictor::http::NetworkError &e) {
                if (e.maybe_sent)
                    return false;
            }
            std::this_thread::sleep_for(30ms);
        }
        return false;
    }
    if (c.name == "both.parallel") {
        // Populate the credential cache before testing multiplexed requests.
        if (ask(1).body != answer(1))
            return false;
        auto a = std::async(std::launch::async, [&] { return ask(5); });
        const auto b = ask(3);
        const auto first = a.get();
        return first.status == 200 && b.status == 200 && first.body == answer(5) && b.body == answer(3);
    }
    try {
        const auto result = ask(c.n);
        if (c.request_only)
            return true; // server checks the decoded request separately
        if (c.error) {
            const auto &expected = errors[c.error - 1];
            const auto data = lictor::js::parse(result.body);
            return result.status == expected.status && data && data->at("error").as_string() == expected.word;
        }
        if (c.name == "both.expired")
            return result.status == 200 && ask(5).body == answer(5);
        if (c.name == "response.bad-reply" || c.name == "response.bad-messages")
            return false;
        if (result.status != 200)
            return false;
        if (c.n != 14)
            return result.body == answer(c.n);
        const auto data = lictor::js::parse(result.body);
        return data && data->at("seq").as_number() == 7 && data->at("messages") == Json::array({"fixture"});
    } catch (const lictor::http::NetworkError &e) {
        return e.maybe_sent && (c.name == "response.bad-reply" || c.name == "response.bad-messages");
    }
}

bool round_trip(const Case &c) {
    const auto own = make_keys();
    int fds[2];
    if (pipe(fds) != 0)
        return false;
    const auto child = fork();
    if (child < 0)
        return false;
    if (child == 0) {
        close(fds[1]);
        try {
            _exit(client(c, own, fds[0]) ? 0 : 1);
        } catch (...) {
            _exit(2);
        }
    }
    close(fds[0]);
    const auto peer = make_keys();
    FakeAuthority authority(own, peer, "fixture", synthetic);
    std::atomic<int> count{0};
    std::atomic<bool> valid{true};
    std::mutex order;
    std::optional<celeritas::Reply> pending;
    std::string held;
    const auto handle = [&](const celeritas::Request &r, const celeritas::Reply &reply) {
        if (c.name.ends_with(".0503")) {
            for (int i = 0; i < 300 && !(c.name == "request.0503" ? authority.waited : authority.adopted); ++i)
                std::this_thread::sleep_for(10ms);
        }
        const int n = r.operation - 0x0900;
        const int attempt = ++count;
        const bool parallel = c.name == "both.parallel" || c.name == "both.reconnect";
        const bool warmup = c.name == "both.parallel" && attempt == 1;
        if ((warmup ? n != 1 : parallel ? (n != 5 && n != 3) : n != c.n) || !received(n, r))
            valid = false;
        if (c.error) {
            reply.refuse(
                {.code = static_cast<std::uint16_t>(0x0900 + c.error), .retryable = false, .message = "fixture", .diagnostics = {}});
            return;
        }
        if (c.name == "both.expired" && attempt == 1)
            authority.expire();
        if (c.name == "both.reconnect" && n != (attempt == 1 ? 5 : 3))
            valid = false;
        Json body = Json::object({{"reply", answer(n)}});
        if (n == 14)
            body = Json::object({{"seq", 7}, {"messages", Json::array({"fixture"})}});
        if (c.name == "response.bad-messages")
            body = Json::object({{"messages", false}});
        if (c.name == "both.reconnect" && attempt == 1) {
            pending = reply;
            return;
        }
        if (c.name == "response.bad-reply")
            body = Json::object({{"reply", 42}});
        const auto bytes = portus::cbor_encode(body).bytes.value();
        if (c.name == "both.parallel" && !warmup) {
            const std::lock_guard lock(order);
            if (!pending) {
                pending = reply;
                held = bytes;
                return;
            }
            if (!reply.finish(bytes) || !pending->finish(held))
                valid = false;
        } else {
            if (!reply.finish(bytes))
                valid = false;
            if (c.name == "response.duplicate-answer" && reply.finish(bytes))
                valid = false;
        }
    };
    FakeRegistry registry(peer, own, authority, handle);
    const auto coords = registry.url() + " " + authority.url() + " " + authority.identity.fingerprint + "\n";
    const auto sent = write(fds[1], coords.data(), coords.size());
    close(fds[1]);
    if (c.name == "response.0503") {
        for (int i = 0; i < 500 && !authority.waited; ++i)
            std::this_thread::sleep_for(10ms);
        authority.list_registry(true);
    }
    std::unique_ptr<FakeRegistry> recovered;
    if (c.name == "both.reconnect") {
        for (int i = 0; i < 500 && count == 0; ++i)
            std::this_thread::sleep_for(10ms);
        const auto port = registry.port();
        registry.stop();
        recovered = std::make_unique<FakeRegistry>(peer, own, authority, handle, port);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
        sent != static_cast<ssize_t>(coords.size()))
        return false;
    if (c.name == "request.invalid-auth")
        return authority.denied && count == 0 && authority.sessions() == 0;
    if (c.name == "request.unknown")
        return authority.opened && count == 0;
    if (!authority.opened || !authority.granted)
        return false;
    if (c.name == "request.0503" && !authority.waited)
        return false;
    if (c.name == "response.0503" && !authority.adopted)
        return false;
    const bool renewed = c.name == "both.expired" || c.error == 2;
    return valid && count == (c.name == "both.parallel" ? 3 : (renewed || c.name == "both.reconnect" ? 2 : 1)) &&
           authority.issued().size() == (renewed ? 2U : 1U) && authority.sessions() == 1;
}

// Change only ALPN. A successful v4 control handshake rules out an unusable pin,
// fixture key or socket being mistaken for a v3 rejection.
bool negotiate(const Keys &own, const Keys &peer, const std::string &url, bool legacy) {
    const auto ctx = portus::TlsMutualContext::create(
        portus::TlsRole::client, {own.certificate, own.private_key, legacy ? "ludiars-service/3" : std::string(portus::kServiceAlpn),
                                  [&](const portus::TlsPeerView &p) {
                                      return p.key_sha256 == peer.fingerprint ? std::optional<std::string>("registry") : std::nullopt;
                                  }});
    if (!ctx.context)
        return false;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(std::stoi(url.substr(url.rfind(':') + 1))));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    portus::TlsPeer accepted;
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(ctx.context->native_handle()), SSL_free);
    bool ok = false;
    if (ssl && connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0 && SSL_set_fd(ssl.get(), fd) == 1) {
        SSL_set_app_data(ssl.get(), &accepted);
        ERR_clear_error();
        const int result = SSL_connect(ssl.get());
        ok = legacy ? result != 1 && ERR_GET_REASON(ERR_peek_last_error()) == kNoApplicationProtocol
                    : result == 1 && SSL_version(ssl.get()) == TLS1_3_VERSION && accepted.key_sha256 == peer.fingerprint;
    }
    close(fd);
    return ok;
}

bool versions() {
    const auto own = make_keys(), peer = make_keys();
    FakeAuthority authority(own, peer, "fixture", synthetic);
    FakeRegistry registry(peer, own, authority);
    return portus::kServiceAlpn == "ludiars-service/4" && portus::kServiceSubprotocol == "ludiars-service.4" &&
           negotiate(own, peer, registry.url(), false) && negotiate(own, peer, registry.url(), true) && registry.take().empty();
}

bool frames(Kind kind, std::string_view test) {
    constexpr std::uint16_t id = 413;
    const auto call = reg::call_for(routes[6].path, request(7)).value();
    const auto bytes = portus::cbor_encode(kind == Kind::request ? call.params : Json::object({{"reply", answer(7)}})).bytes.value();
    const auto body = kind == Kind::request ? portus::encode_service_request({call.operation, 1, synthetic, "", bytes}).value() : bytes;
    if (test == "limit")
        return !portus::encode_service_message(kind, id, std::string(portus::kServiceFrameMaxLogicalBody + 1, 'x'), true);
    if (test == "zero-id")
        return !portus::encode_service_frame(kind, 0, body.substr(0, 32));
    auto frames = portus::encode_service_message(kind, id, body, true).value();
    if (frames.size() < 3)
        return false;
    portus::ServiceFrameReader reader;
    portus::ServiceFrameReassembler join;
    if (test == "crc") {
        frames[0].back() ^= 1;
        reader.append(frames[0]);
        return !reader.next() && reader.failed();
    }
    if (test == "order")
        std::swap(frames[1], frames[2]);
    if (test == "duplicate")
        frames[1] = frames[0];
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const std::string_view piece = frames[i];
        reader.append(piece.substr(0, 1));
        if (reader.next() || reader.failed())
            return false;
        reader.append(piece.substr(1));
        auto chunk = reader.next();
        if (!chunk || reader.buffered() != 0)
            return false;
        const auto result = join.push(std::move(*chunk));
        if (test == "order" || test == "duplicate") {
            if (i == 1)
                return !result && join.failed();
        }
        if (test == "timeout" && i == 0)
            return !result && !join.check_timeouts(portus::ServiceFrameReassembler::Clock::now() + 11s) && join.failed();
        if (i + 1 < frames.size()) {
            if (result || join.failed())
                return false;
            continue;
        }
        if (!result || result->request_id != id || result->kind != kind || !result->end_stream || result->body != body ||
            join.active_count() || join.buffered_bytes())
            return false;
        if (kind == Kind::request) {
            const auto req = portus::decode_service_request(result->body);
            return req && req->operation == 0x0907 && req->contract_version == 1 && req->service_auth == synthetic &&
                   req->subject_auth.empty() && req->params == bytes;
        }
        return portus::cbor_decode(result->body).value.value().at("reply").as_string() == answer(7);
    }
    return false;
}

bool receipt_case(const std::string &name) {
    using D = lictor::DeliveryDecision;
    DeliveryFixture store;
    auto permit = fixture_permit("registered", "antigravity-cli", "delivery-a", "synthetic");
    lictor::DeliveryGuard guard{store.path, [&](const std::string &) { return permit; }};
    const auto event = fixture_input(permit);
    const auto submit = [&] { return guard.reserve("registered", "antigravity-cli", event); };
    if (name == "request.direct") {
        permit.direct_unavailable = false;
        return submit() == D::denied;
    }
    if (name == "request.unapproved") {
        permit.authorized = false;
        return submit() == D::denied && lictor::DeliveryGuard{}.reserve(permit.session, permit.provider, event) == D::denied;
    }
    if (name == "request.mismatch") {
        for (auto key : {"target_session_id", "owner_id", "project_id", "conversation_id", "provider", "delivery_id", "source", "text"}) {
            auto bad = event;
            bad.set(key, "foreign");
            if (guard.reserve(permit.session, permit.provider, bad) != D::denied)
                return false;
            bad.set(key, nullptr);
            if (guard.reserve(permit.session, permit.provider, bad) != D::denied)
                return false;
        }
        return submit() == D::reserved;
    }
    if (name == "response.no-ledger") {
        guard.ledger = store.folder.file("missing.db");
        return submit() == D::unavailable && !std::filesystem::exists(guard.ledger);
    }
    if (name == "both.restart") {
        // The first process dies after the committed reservation, without a PTY acknowledgment.
        const auto pid = fork();
        if (pid < 0)
            return false;
        if (pid == 0)
            _exit(submit() == D::reserved ? 0 : 1);
        int code = 0;
        return waitpid(pid, &code, 0) == pid && WIFEXITED(code) && WEXITSTATUS(code) == 0 && submit() == D::duplicate;
    }
    if (name == "both.concurrent") {
        auto first = std::async(std::launch::async, submit);
        const auto b = submit();
        const auto a = first.get();
        return (a == D::reserved && b == D::duplicate) || (b == D::reserved && a == D::duplicate);
    }
    if (submit() != D::reserved)
        return false;
    if (name == "response.replayed")
        return submit() == D::duplicate;
    if (name == "response.conflict") {
        permit.text = "changed";
        return guard.reserve(permit.session, permit.provider, fixture_input(permit)) == D::conflict;
    }
    if (name == "response.changed-pin") {
        const auto original = permit;
        for (auto field : {&lictor::DeliveryPermit::owner, &lictor::DeliveryPermit::provider, &lictor::DeliveryPermit::project,
                           &lictor::DeliveryPermit::conversation}) {
            permit = original;
            permit.delivery = "delivery-b";
            permit.*field = "changed";
            if (guard.reserve(permit.session, permit.provider, fixture_input(permit)) != D::conflict)
                return false;
        }
        permit = original;
        permit.delivery = "delivery-b";
        return guard.reserve(permit.session, permit.provider, fixture_input(permit)) == D::reserved;
    }
    return false;
}

bool run(const std::string &name) {
    if (name == "both.reconnect" || name == "response.duplicate-answer" || name == "request.invalid-auth")
        return round_trip({name});
    if (name == "both.v3")
        return versions();
    if (name == "request.unknown")
        return round_trip({name});
    if (name == "request.length")
        return !portus::decode_service_request(std::string(8, 'x')) &&
               !portus::encode_service_request({0x0901, 1, std::string(65536, 'x'), "", ""});
    if (name == "response.length")
        return !portus::decode_service_error(std::string(5, 'x'));
    if (name == "both.parallel" || name == "both.expired" || name == "response.bad-reply")
        return round_trip({name});
    if (name == "response.bad-messages")
        return round_trip({name, 14});
    for (int i = 0; i < 7; ++i)
        if (name == std::string("response.error-") + errors[i].id)
            return round_trip({name, 5, i + 1});
    for (const auto side : {std::string_view("request"), std::string_view("response")}) {
        if (!name.starts_with(std::string(side) + "."))
            continue;
        const auto key = name.substr(side.size() + 1);
        if (key == "0501" || key == "0502" || key == "0503")
            return round_trip({name});
        for (int i = 0; i < 15; ++i)
            if (key == routes[i].id)
                return round_trip({name, i + 1, 0, side == "request"});
        for (auto t : {"fragment", "order", "duplicate", "timeout", "crc", "zero-id", "limit"})
            if (key == t)
                return frames(side == "request" ? Kind::request : Kind::response, key);
    }
    return receipt_case(name);
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    try {
        if (!run(argv[1]))
            return 1;
        std::printf("SFPC4_VERIFIED %s\n", argv[1]);
        return 0;
    } catch (...) {
        return 1;
    } // never print raw exceptions, keys, or wire data
}
