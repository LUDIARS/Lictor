// Domain: session-coordination
#include "lictor/registry/registry_link.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>
#include <utility>

#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/tls_mutual.hpp>

#include "lictor/concordia.hpp"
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
constexpr std::uintmax_t kMaxFileBytes = std::uintmax_t{64} * 1024;

constexpr const char* kLocalNameEnv = "LICTOR_REGISTRY_LOCAL_NAME";
constexpr const char* kPrivateKeyEnv = "LICTOR_REGISTRY_KEY_FILE";
constexpr const char* kPeerKeyEnv = "LICTOR_REGISTRY_PEER_KEY";
constexpr std::size_t kMaxPeerKeys = 2;
constexpr const char* kServiceAuthEnv = "LICTOR_REGISTRY_AUTH_FILE";

std::string value_of(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    return it == env.end() ? std::string() : str::trim(it->second);
}

// The text of the file that the environment variable `key` named. An error names the variable, never the content.
std::string read_file(const std::string& path, const char* key) {
    if (path.empty()) throw RegistryConfigError(std::string(key) + " is not set");
    const std::filesystem::path file(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size == 0 || size > kMaxFileBytes) throw RegistryConfigError(std::string(key) + " names no usable file");
    std::ifstream in(file, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    if (!in || text.empty()) throw RegistryConfigError(std::string(key) + " names a file that cannot be read");
    return text;
}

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

std::optional<RegistryOptions> load_registry_options(const proc::Env& env) {
    RegistryOptions out;
    out.service = value_of(env, kRegistryServiceEnv);
    if (out.service.empty()) return std::nullopt;
    out.local_name = value_of(env, kLocalNameEnv);
    out.private_key_pem = read_file(value_of(env, kPrivateKeyEnv), kPrivateKeyEnv);
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    for (const auto& part : str::split(value_of(env, kPeerKeyEnv), ",")) {
        const std::string key = str::trim(part);
        if (key.size() != 64 || !std::ranges::all_of(key, hex) || out.peer_keys.size() == kMaxPeerKeys)
            throw RegistryConfigError(std::string(kPeerKeyEnv) + " is not one or two SHA-256 in lowercase hex");
        out.peer_keys.push_back(key);
    }
    out.service_auth_file = value_of(env, kServiceAuthEnv);
    (void)read_file(out.service_auth_file, kServiceAuthEnv);
    return out;
}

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

struct RegistryLink::State {
    std::string service_auth_file;
    std::unique_ptr<celeritas::Node> node;
    std::optional<celeritas::Peer> peer;
};

RegistryLink::RegistryLink(RegistryOptions options) : state_(std::make_unique<State>()) {
    celeritas::NodeOptions node;
    node.service = kOwnService;
    try {
        // The registry knows this side by its key alone, so the certificate is made anew each time.
        node.identity.certificate_pem = portus::tls_self_signed(options.private_key_pem);
    } catch (const std::invalid_argument&) {
        throw RegistryConfigError(std::string(kPrivateKeyEnv) + " is not an Ed25519 private key");
    }
    node.identity.private_key_pem = std::move(options.private_key_pem);
    node.peer_check = [keys = options.peer_keys, service = options.service](const celeritas::PeerKey& peer) {
        return std::ranges::find(keys, peer.sha256) != keys.end() ? std::optional(service) : std::nullopt;
    };
    node.local = false;  // it only calls; several Lictors run on one PC
    auto started = celeritas::Node::start(std::move(node));
    if (!started.node) throw RegistryConfigError("the session registry link cannot start: " + std::string(celeritas::to_string(started.error)));
    state_->service_auth_file = std::move(options.service_auth_file);
    state_->node = std::move(started.node);
    state_->peer = state_->node->peer({.service = options.service, .local_name = options.local_name});
}

RegistryLink::~RegistryLink() = default;

http::Response RegistryLink::request(const std::string& path, const http::Request& req) const {
    const auto call = call_for(path, req);
    if (!call) return refusal(404, "not_served", "the session registry has no such endpoint");
    auto params = portus::cbor_encode(call->params);
    if (!params.bytes) return refusal(400, "invalid", "the request cannot be carried");
    std::string service_auth;
    try {
        service_auth = str::trim(read_file(state_->service_auth_file, kServiceAuthEnv));
    } catch (const RegistryConfigError& e) {
        throw http::NetworkError(e.what(), false);
    }
    const auto wait = req.timeout_ms > 0 ? std::chrono::milliseconds(req.timeout_ms) : kDefaultWait;
    // An answer of another shape breaks the contract: it counts as none.
    const auto accept = [&](const Json& body) {
        const Json* carried = body.is_object() ? body.find(call->delivery ? "messages" : "reply") : nullptr;
        return carried && (call->delivery ? carried->is_array() : carried->is_string());
    };
    const auto answer = state_->peer->call({.operation = call->operation,
                                            .contract_version = kContractVersion,
                                            .service_auth = std::move(service_auth),
                                            .subject_auth = {},
                                            .params = std::move(*params.bytes)},
                                           wait, accept);
    if (answer.body) return {200, call->delivery ? js::stringify(*answer.body) : answer.body->at("reply").as_string(), {}};
    if (answer.refused) {
        const int status = status_for(answer.refused->code);
        return refusal(status, word_for(status), answer.refused->message);
    }
    throw http::NetworkError("the session registry did not answer: " + std::string(celeritas::to_string(answer.lost)),
                             answer.lost != celeritas::Lost::NotSent);
}

void mount_registry(proc::Env env) {
    struct Lazy {
        std::mutex mu;
        proc::Env env;
        std::unique_ptr<RegistryLink> link;
    };
    // Lives until exit: a request that waits for a delivery may still be under way then.
    auto* lazy = new Lazy();
    lazy->env = std::move(env);
    http::mount(kRegistryBase, [lazy](const std::string& path, const http::Request& req) {
        const RegistryLink* link = nullptr;
        {
            std::lock_guard lock(lazy->mu);
            if (!lazy->link) {
                try {
                    auto options = load_registry_options(lazy->env);
                    if (!options) throw RegistryConfigError(std::string(kRegistryServiceEnv) + " is not set");
                    lazy->link = std::make_unique<RegistryLink>(std::move(*options));
                } catch (const RegistryConfigError& e) {
                    throw http::NetworkError(e.what(), false);
                }
            }
            link = lazy->link.get();
        }
        return link->request(path, req);
    });
}

}  // namespace lictor::registry
