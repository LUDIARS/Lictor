// Domain: test-support
#include "link_fakes.hpp"

#include <chrono>
#include <optional>
#include <stdexcept>
#include <thread>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <portus/cbor.hpp>
#include <portus/crypto.hpp>
#include <portus/service_session.hpp>
#include <portus/tls_mutual.hpp>
#include <portus/util.hpp>

namespace lictor::tests {

namespace {

using portus::Json;
using portus::ServiceLinkOperation;

constexpr std::uint16_t kContract = 0x0900;

std::string encoded(const Json& body) { return portus::cbor_encode(body).bytes.value_or(""); }

std::unique_ptr<celeritas::Node> started(celeritas::NodeOptions options) {
    options.local = false;
    options.remote = celeritas::RemoteListener{.address = "127.0.0.1", .port = 0};
    auto out = celeritas::Node::start(std::move(options));
    if (!out.node) throw std::runtime_error("a fake cannot listen: " + out.detail);
    return std::move(out.node);
}

std::string url_of(const celeritas::Node& node) { return "wss://127.0.0.1:" + std::to_string(node.remote_port()); }

}  // namespace

Keys make_keys() {
    EVP_PKEY* key = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
    BIO* out = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(out, key, nullptr, nullptr, 0, nullptr, nullptr);
    char* data = nullptr;
    const long size = BIO_get_mem_data(out, &data);
    Keys keys;
    keys.private_key.assign(data, static_cast<std::size_t>(size > 0 ? size : 0));
    BIO_free(out);
    EVP_PKEY_free(key);
    keys.certificate = portus::tls_self_signed(keys.private_key);
    keys.fingerprint = portus::tls_key_sha256(keys.certificate).value_or("");
    return keys;
}

FakeAuthority::FakeAuthority(const Keys& lictor, const Keys& registry, std::string client_id, std::string client_secret)
    : lictor_key_(lictor.fingerprint), registry_key_(registry.fingerprint), basic_(std::move(client_id) + ":" + std::move(client_secret)) {
    celeritas::NodeOptions options;
    options.service = "cernere";
    options.identity = {identity.certificate, identity.private_key};
    options.peer_check = [this](const celeritas::PeerKey& key) { return key.sha256 == lictor_key_ ? std::optional<std::string>("lictor") : std::nullopt; };
    options.verify = [this](const celeritas::Credentials& given) -> std::optional<celeritas::Caller> {
        const bool opens = given.operation == static_cast<std::uint16_t>(ServiceLinkOperation::open_session);
        if (given.service_auth != (opens ? basic_ : "own-token")) return std::nullopt;
        return celeritas::Caller{given.connected_service, std::nullopt};
    };
    for (const auto operation : {ServiceLinkOperation::open_session, ServiceLinkOperation::issue_service_auth, ServiceLinkOperation::wait_register})
        options.operations.push_back({.number = static_cast<std::uint16_t>(operation),
                                      .contract_versions = {portus::kServiceLinkVersion},
                                      .errors = {.version_unsupported = 0x0501, .unauthenticated = 0x0502, .busy = 0x0506, .unavailable = 0x0507},
                                      .handle = [this](celeritas::Request&& request, const celeritas::Reply& reply) { answer(request, reply); }});
    node_ = started(std::move(options));
}

FakeAuthority::~FakeAuthority() {
    {
        const std::lock_guard lock(mu_);
        stopping_ = true;
    }
    changed_.notify_all();
    node_->stop();
}

std::string FakeAuthority::url() const { return url_of(*node_); }

std::vector<std::string> FakeAuthority::issued() {
    const std::lock_guard lock(mu_);
    return issued_;
}

bool FakeAuthority::accepts(const std::string& token) {
    const std::lock_guard lock(mu_);
    for (std::size_t i = expired_; i < issued_.size(); ++i)
        if (issued_[i] == token) return true;
    return false;
}

void FakeAuthority::expire() {
    const std::lock_guard lock(mu_);
    expired_ = issued_.size();
}

void FakeAuthority::list_registry(bool listed) {
    {
        const std::lock_guard lock(mu_);
        listed_ = listed;
        ++revision_;
    }
    changed_.notify_all();
}

int FakeAuthority::sessions() {
    const std::lock_guard lock(mu_);
    return sessions_;
}

Json FakeAuthority::listing() const {
    Json peers = Json::array();
    if (listed_)
        peers.push_back(Json::object({{"service", "registry"}, {"keys", Json::array({registry_key_})}, {"generation", 1}, {"inbound", false}, {"outbound", true}, {"scopes", Json::array()}}));
    const Json key = Json::object({{"kid", "k1"}, {"publicKey", portus::base64_encode(std::string(32, 'k'))}});
    return Json::object({{"revision", "r" + std::to_string(revision_)}, {"signingKeys", Json::array({key})}, {"peers", std::move(peers)}});
}

void FakeAuthority::answer(const celeritas::Request& request, const celeritas::Reply& reply) {
    std::unique_lock lock(mu_);
    Json body = Json::object();
    if (request.operation == static_cast<std::uint16_t>(ServiceLinkOperation::open_session)) {
        ++sessions_;
        body = Json::object({{"session", "s" + std::to_string(sessions_)}, {"token", "own-token"}, {"expiresInMs", 900'000}, {"register", listing()}});
    } else if (request.operation == static_cast<std::uint16_t>(ServiceLinkOperation::issue_service_auth)) {
        issued_.push_back("issued-token-" + portus::base64url_encode(portus::random_bytes(12)));
        body = Json::object({{"token", issued_.back()}, {"expiresInMs", 900'000}});
    } else {
        const std::string known = request.params.at("revision").as_string();
        const auto now = [&] { return "r" + std::to_string(revision_); };
        changed_.wait_for(lock, std::chrono::seconds(2), [&] { return stopping_ || known != now(); });
        if (known != now()) body = Json::object({{"register", listing()}});
    }
    lock.unlock();
    reply.finish(encoded(body));
}

FakeRegistry::FakeRegistry(const Keys& own, const Keys& lictor, FakeAuthority& authority) {
    celeritas::NodeOptions options;
    options.service = "registry";
    options.identity = {own.certificate, own.private_key};
    options.peer_check = [known = lictor.fingerprint](const celeritas::PeerKey& peer) { return peer.sha256 == known ? std::optional<std::string>("lictor") : std::nullopt; };
    options.verify = [&authority](const celeritas::Credentials& c) {
        return authority.accepts(c.service_auth) ? std::optional(celeritas::Caller{c.connected_service, std::nullopt}) : std::nullopt;
    };
    for (std::uint16_t n = 1; n <= 0x0e; ++n)
        options.operations.push_back({.number = static_cast<std::uint16_t>(kContract + n),
                                      .contract_versions = {1},
                                      .errors = {.version_unsupported = kContract + 1, .unauthenticated = kContract + 2, .busy = kContract + 6, .unavailable = kContract + 7},
                                      .handle = [this, n](celeritas::Request&& r, const celeritas::Reply& reply) { on(n, r.params, reply); }});
    node_ = started(std::move(options));
}

std::string FakeRegistry::url() const { return url_of(*node_); }

std::vector<std::pair<std::uint16_t, Json>> FakeRegistry::take() {
    const std::lock_guard lock(mu_);
    return std::exchange(seen_, {});
}

void FakeRegistry::on(std::uint16_t n, const Json& params, const celeritas::Reply& reply) {
    {
        const std::lock_guard lock(mu_);
        seen_.emplace_back(n, params);
    }
    if (n == 0x01) {
        reply.finish(encoded(Json::object({{"reply", R"({"session":{"id":"lictor-a"},"session_secret":"0123456789abcdef"})"}})));
    } else if (n == 0x0e) {
        const bool first = params.at("after").as_number() == 0 && params.at("waitMs").as_number() > 0;
        Json messages = Json::array();
        if (first) messages.push_back(R"({"type":"chat","load":0.5})");
        else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        reply.finish(encoded(Json::object({{"seq", first ? 1 : params.at("after").as_number()}, {"messages", messages}})));
    } else if (n == 0x0a) {
        reply.refuse({.code = kContract + 5, .retryable = false, .message = "the question is already closed", .diagnostics = {}});
    } else if (n == 0x06) {
        reply.finish(encoded(Json::object({{"other", 1}})));  // breaks the contract
    } else if (n == 0x07) {
        reply.finish(encoded(Json::object({{"reply", params.at("body")}})));  // the same body back
    } else {
        reply.finish(encoded(Json::object({{"reply", R"({"ok":true,"load":0.5})"}})));
    }
}

}  // namespace lictor::tests
