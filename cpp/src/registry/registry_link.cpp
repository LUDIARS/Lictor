// Domain: session-coordination
#include "lictor/registry/registry_link.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <mutex>
#include <string_view>
#include <utility>

#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/service_session.hpp>
#include <portus/service_trust.hpp>
#include <portus/tls_mutual.hpp>

#include "lictor/jsutil.hpp"
#include "lictor/session_secret.hpp"

namespace lictor::registry {

namespace {
constexpr const char* kOwnService = "lictor";
// Provisional until the numbers are assigned; both sides change together.
constexpr std::uint16_t kContract = 0x0900;
constexpr std::uint16_t kContractVersion = 1;
constexpr std::uint16_t kStart = kContract + 0x01;
constexpr std::uint16_t kEnd = kContract + 0x02;
constexpr std::uint16_t kUpdate = kContract + 0x03;
constexpr std::uint16_t kAddTarget = kContract + 0x04;
constexpr std::uint16_t kAddEvent = kContract + 0x05;
constexpr std::uint16_t kWriteStat = kContract + 0x06;
constexpr std::uint16_t kAddFrame = kContract + 0x07;
constexpr std::uint16_t kAskPermission = kContract + 0x08;
constexpr std::uint16_t kAskQuestion = kContract + 0x09;
constexpr std::uint16_t kAnswerQuestion = kContract + 0x0a;
constexpr std::uint16_t kResolveQuestion = kContract + 0x0b;
constexpr std::uint16_t kReadPending = kContract + 0x0c;
constexpr std::uint16_t kReportEnd = kContract + 0x0d;
constexpr std::uint16_t kWaitDelivery = kContract + 0x0e;
constexpr std::uint16_t kReportStage = kContract + 0x0f;

// The registry answers at once; this only bounds a caller that gave no limit.
constexpr std::chrono::milliseconds kDefaultWait{10'000};
// A refused credential is given up for a new one, but not more often than this.
constexpr std::chrono::seconds kRenewEvery{30};

std::string header(const http::Request& req, std::string_view name) {
    const auto it = std::ranges::find(req.headers, name, &std::pair<std::string, std::string>::first);
    return it == req.headers.end() ? std::string() : it->second;
}

struct Route {
    const char* method;
    std::string_view tail;
    std::uint16_t operation;
};
constexpr std::array kRoutes{
    Route{"DELETE", "", kEnd},
    Route{"PATCH", "", kUpdate},
    Route{"PATCH", "/working-targets", kAddTarget},
    Route{"POST", "/event", kAddEvent},
    Route{"POST", "/transcript-frame", kAddFrame},
    Route{"POST", "/permission-request", kAskPermission},
    Route{"POST", "/pending-question", kAskQuestion},
    Route{"POST", "/answer-question", kAnswerQuestion},
    Route{"GET", "/pending-tasks", kReadPending},
    Route{"POST", "/session-end-done", kReportEnd},
    Route{"POST", "/deliveries", kWaitDelivery},
    Route{"POST", "/launch-stage", kReportStage},
};

constexpr std::string_view kSessions = "/v1/sessions";
constexpr std::string_view kStats = "/v1/stat/";
constexpr std::string_view kQuestion = "/pending-question/";
constexpr std::string_view kResolve = "/resolve";

// The number in "/pending-question/<n>/resolve".
std::optional<std::int64_t> question_to_resolve(std::string_view tail) {
    if (!tail.starts_with(kQuestion) || !tail.ends_with(kResolve) || tail.size() <= kQuestion.size() + kResolve.size()) return std::nullopt;
    const std::string_view digits = tail.substr(kQuestion.size(), tail.size() - kQuestion.size() - kResolve.size());
    std::int64_t number = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (ec != std::errc() || end != digits.data() + digits.size()) return std::nullopt;
    return number;
}

double whole(const std::optional<Json>& body, const char* key) {
    const Json* v = body && body->is_object() ? body->find(key) : nullptr;
    return v && v->is_number() ? v->as_number() : 0;
}

http::Response refusal(int status, const std::string& word, const std::string& message) {
    return {status, js::stringify(Json::object({{"error", word}, {"message", message}})), {}};
}

const char* word_for(int status) {
    switch (status) {
        case 400: return "invalid";
        case 401: return "unauthenticated";
        case 404: return "not_found";
        case 409: return "conflict";
        case 429: return "busy";
        default: return "unavailable";
    }
}
}  // namespace

std::optional<Call> call_for(const std::string& path, const http::Request& req) {
    const std::string body = req.body.value_or("{}");
    if (path == kSessions && req.method == "POST") return Call{kStart, Json::object({{"body", body}})};

    Json params = Json::object({{"session", header(req, kSessionIdHeader)}, {"secret", header(req, kSessionSecretHeader)}});
    if (path.starts_with(kStats) && req.method == "POST") {
        params.set("body", body);
        return Call{kWriteStat, std::move(params)};
    }
    if (!path.starts_with(kSessions) || path.size() <= kSessions.size() + 1 || path[kSessions.size()] != '/') return std::nullopt;
    const auto slash = path.find('/', kSessions.size() + 1);
    const std::string_view tail = slash == std::string::npos ? std::string_view() : std::string_view(path).substr(slash);
    if (const auto question = question_to_resolve(tail); question && req.method == "POST") {
        params.set("question", *question);
        return Call{kResolveQuestion, std::move(params)};
    }
    const auto route = std::ranges::find_if(kRoutes, [&](const Route& r) { return req.method == r.method && tail == r.tail; });
    if (route == kRoutes.end()) return std::nullopt;
    if (route->operation == kWaitDelivery) {
        const auto parsed = js::parse(body);
        params.set("after", static_cast<std::int64_t>(whole(parsed, "after")));
        params.set("waitMs", static_cast<std::int64_t>(whole(parsed, "wait_ms")));
        return Call{kWaitDelivery, std::move(params), true};
    }
    params.set("body", body);
    return Call{route->operation, std::move(params)};
}

int status_for(std::uint16_t error) {
    switch (error) {
        case kContract + 0x02: return 401;  // unauthenticated
        case kContract + 0x01:              // version_unsupported
        case kContract + 0x03: return 400;  // invalid
        case kContract + 0x04: return 404;  // not_found
        case kContract + 0x05: return 409;  // conflict
        case kContract + 0x06: return 429;  // busy: nothing was done
        default: return 503;
    }
}

namespace {

portus::ServiceLinkAnswer ask_authority(const celeritas::Peer& authority, portus::ServiceLinkOperation operation, const std::string& service_auth,
                                        const Json& params, std::chrono::milliseconds wait) {
    auto body = portus::cbor_encode(params);
    if (!body.bytes) return {std::nullopt, "the request cannot be carried"};
    auto answer = authority.call({.operation = static_cast<std::uint16_t>(operation),
                                  .contract_version = portus::kServiceLinkVersion,
                                  .service_auth = service_auth,
                                  .subject_auth = {},
                                  .params = std::move(*body.bytes)},
                                 wait);
    if (answer.body) return {std::move(answer.body), {}};
    if (answer.refused) return {std::nullopt, "refused (" + std::to_string(answer.refused->code) + ")"};
    return {std::nullopt, std::string(celeritas::to_string(answer.lost))};
}

}  // namespace

struct RegistryLink::State {
    std::string service;
    std::string fingerprint;
    portus::ServiceTrust trust;
    std::unique_ptr<celeritas::Node> node;  // asks trust
    std::unique_ptr<portus::ServiceSession> session;
    std::optional<celeritas::Peer> peer;
    std::mutex mu;
    std::optional<std::chrono::steady_clock::time_point> renewed;

    explicit State(const RegistryOptions& options)
        : service(options.service), trust(kOwnService, portus::ServicePeer{.service = options.authority.service, .keys = options.authority.keys}) {}

    // Whether the refused credential was given up, so that asking again makes sense.
    bool renew() {
        const std::lock_guard lock(mu);
        const auto now = std::chrono::steady_clock::now();
        if (renewed && now - *renewed < kRenewEvery) return false;
        renewed = now;
        session->forget_token(service);
        return true;
    }
};

RegistryLink::RegistryLink(RegistryOptions options) : state_(std::make_unique<State>(options)) {
    celeritas::NodeOptions node;
    node.service = kOwnService;
    try {
        // The others know this side by its key alone, so the certificate is made anew each time.
        node.identity.certificate_pem = portus::tls_self_signed(options.private_key_pem);
    } catch (const std::invalid_argument&) {
        throw RegistryConfigError("the key is not an Ed25519 private key");
    }
    state_->fingerprint = portus::tls_key_sha256(node.identity.certificate_pem).value_or("");
    node.identity.private_key_pem = std::move(options.private_key_pem);
    node.peer_check = [trust = &state_->trust](const celeritas::PeerKey& peer) { return trust->service_for_key(peer.sha256); };
    node.local = false;  // it only calls
    auto started = celeritas::Node::start(std::move(node));
    if (!started.node) throw RegistryConfigError("the session registry link cannot start: " + std::string(celeritas::to_string(started.error)));
    state_->node = std::move(started.node);
    state_->peer = state_->node->peer({.service = options.service, .local_name = {}, .url = options.url, .local = false});

    portus::ServiceSessionOptions session;
    session.client_id = std::move(options.client_id);
    session.client_secret = std::move(options.client_secret);
    session.key_sha256 = state_->fingerprint;
    session.call = [authority = state_->node->peer({.service = options.authority.service, .local_name = {}, .url = options.authority.url, .local = false})](
                       portus::ServiceLinkOperation operation, const std::string& service_auth, const Json& params, std::chrono::milliseconds wait) {
        return ask_authority(authority, operation, service_auth, params, wait);
    };
    session.changed = [node = state_->node.get()] { node->recheck_peers(); };
    session.log = std::move(options.log);
    state_->session = std::make_unique<portus::ServiceSession>(state_->trust, std::move(session));
    state_->session->start();
}

RegistryLink::~RegistryLink() { stop(); }

const std::string& RegistryLink::fingerprint() const { return state_->fingerprint; }

void RegistryLink::stop() {
    // The connections first: what is under way may end within NodeOptions::stop_drain, then whoever still
    // waits for an answer returns.
    state_->node->stop();
    state_->session->stop();
}

http::Response RegistryLink::request(const std::string& path, const http::Request& req) const {
    const auto call = call_for(path, req);
    if (!call) return refusal(404, "not_served", "the session registry has no such endpoint");
    const auto params = portus::cbor_encode(call->params);
    if (!params.bytes) return refusal(400, "invalid", "the request cannot be carried");
    const auto until = std::chrono::steady_clock::now() + (req.timeout_ms > 0 ? std::chrono::milliseconds(req.timeout_ms) : kDefaultWait);
    // An answer of another shape breaks the contract: it counts as none.
    const auto accept = [&](const Json& body) {
        const Json* carried = body.is_object() ? body.find(call->delivery ? "messages" : "reply") : nullptr;
        return carried && (call->delivery ? carried->is_array() : carried->is_string());
    };
    for (;;) {
        auto service_auth = state_->session->token_for(state_->service);
        if (!service_auth) throw http::NetworkError("there is no credential for the session registry", false);
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
        if (left.count() <= 0) throw http::NetworkError("the credential for the session registry came too late", false);
        const auto answer = state_->peer->call({.operation = call->operation,
                                                .contract_version = kContractVersion,
                                                .service_auth = std::move(*service_auth),
                                                .subject_auth = {},
                                                .params = *params.bytes},
                                               left, accept);
        if (answer.body) return {200, call->delivery ? js::stringify(*answer.body) : answer.body->at("reply").as_string(), {}};
        if (answer.refused) {
            const int status = status_for(answer.refused->code);
            // Refused before anything was done, so it may be asked again.
            if (status == 401 && state_->renew()) continue;
            return refusal(status, word_for(status), answer.refused->message);
        }
        throw http::NetworkError("the session registry did not answer: " + std::string(celeritas::to_string(answer.lost)),
                                 answer.lost != celeritas::Lost::NotSent);
    }
}

}  // namespace lictor::registry
