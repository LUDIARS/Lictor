// Domain: session-coordination
// The registry link over a real connection, with keys made on the spot.
#include "lictor/registry/registry_link.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/tls_mutual.hpp>

#include "check.hpp"
#include "lictor/concordia.hpp"
#include "lictor/rt.hpp"
#include "lictor/session_channel.hpp"

using lictor::tests::check;
namespace reg = lictor::registry;

namespace {

constexpr std::uint16_t kContract = 0x0900;
constexpr const char* kPass = "test-only";

struct Keys {
    std::string certificate;
    std::string private_key;
};

std::string text_of(BIO* bio) {
    char* data = nullptr;
    const long size = BIO_get_mem_data(bio, &data);
    return {data, static_cast<std::size_t>(size > 0 ? size : 0)};
}

// Never saved outside this test's own folder.
Keys make_keys() {
    EVP_PKEY* key = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
    BIO* key_out = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(key_out, key, nullptr, nullptr, 0, nullptr, nullptr);
    Keys out;
    out.private_key = text_of(key_out);
    out.certificate = portus::tls_self_signed(out.private_key);
    BIO_free(key_out);
    EVP_PKEY_free(key);
    return out;
}

std::string encoded(const lictor::Json& body) { return portus::cbor_encode(body).bytes.value_or(""); }

// Plays the registry's side of the contract.
class Registry {
public:
    Registry(const Keys& own, const Keys& client, std::string name) {
        celeritas::NodeOptions options;
        options.service = "registry";
        options.local_name = std::move(name);
        options.identity = {own.certificate, own.private_key};
        options.peer_check = [known = celeritas::public_key_sha256(client.certificate)](const celeritas::PeerKey& peer) {
            return known && peer.sha256 == *known ? std::optional<std::string>("lictor") : std::nullopt;
        };
        options.verify = [](const celeritas::Credentials& c) {
            return c.service_auth == kPass ? std::optional(celeritas::Caller{c.connected_service, std::nullopt}) : std::nullopt;
        };
        for (std::uint16_t n = 1; n <= 0x0e; ++n) {
            options.operations.push_back({.number = static_cast<std::uint16_t>(kContract + n),
                                          .contract_versions = {1},
                                          .errors = {.version_unsupported = kContract + 1, .unauthenticated = kContract + 2, .busy = kContract + 6, .unavailable = kContract + 7},
                                          .handle = [this, n](celeritas::Request&& r, const celeritas::Reply& reply) { on(n, r.params, reply); }});
        }
        auto started = celeritas::Node::start(std::move(options));
        check(started.node != nullptr, "the registry listens: " + started.detail);
        node_ = std::move(started.node);
    }
    void stop() { node_->stop(); }
    std::vector<std::pair<std::uint16_t, lictor::Json>> take() {
        std::lock_guard lock(mu_);
        return std::exchange(seen_, {});
    }

private:
    void on(std::uint16_t n, const lictor::Json& params, const celeritas::Reply& reply) {
        {
            std::lock_guard lock(mu_);
            seen_.emplace_back(n, params);
        }
        if (n == 0x01) {
            reply.finish(encoded(lictor::Json::object({{"reply", R"({"session":{"id":"lictor-a"},"session_secret":"0123456789abcdef"})"}})));
        } else if (n == 0x0e) {
            const bool first = params.at("after").as_number() == 0 && params.at("waitMs").as_number() > 0;
            lictor::Json messages = lictor::Json::array();
            if (first) messages.push_back(R"({"type":"chat","load":0.5})");
            else std::this_thread::sleep_for(std::chrono::milliseconds(20));
            reply.finish(encoded(lictor::Json::object({{"seq", first ? 1 : params.at("after").as_number()}, {"messages", messages}})));
        } else if (n == 0x0a) {
            reply.refuse({.code = kContract + 5, .retryable = false, .message = "the question is already closed", .diagnostics = {}});
        } else if (n == 0x06) {
            reply.finish(encoded(lictor::Json::object({{"other", 1}})));  // breaks the contract
        } else {
            reply.finish(encoded(lictor::Json::object({{"reply", R"({"ok":true,"load":0.5})"}})));
        }
    }

    std::mutex mu_;
    std::vector<std::pair<std::uint16_t, lictor::Json>> seen_;
    std::unique_ptr<celeritas::Node> node_;
};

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

class Folder {
public:
    Folder() : path_(std::filesystem::temp_directory_path() / ("lictor-registry-" + lictor::str::uuid())) { std::filesystem::create_directory(path_); }
    ~Folder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream(path_ / name, std::ios::binary) << text;
        return (path_ / name).string();
    }

private:
    std::filesystem::path path_;
};

std::string config_error(const lictor::proc::Env& env) {
    try {
        (void)reg::load_registry_options(env);
    } catch (const reg::RegistryConfigError& e) {
        return e.what();
    }
    return "";
}

void settings(const Folder& folder, lictor::proc::Env env) {
    check(!reg::load_registry_options({}), "off without a service");
    check(reg::load_registry_options(env).has_value(), "complete settings");
    const std::string key(64, 'a');
    env["LICTOR_REGISTRY_PEER_KEY"] = key + ", " + std::string(64, 'b');
    check(reg::load_registry_options(env)->peer_keys.size() == 2, "two keys while the registry changes its own");
    for (const auto& wrong : {std::string("guess"), key + "," + key + "," + key, key + ","}) {
        env["LICTOR_REGISTRY_PEER_KEY"] = wrong;
        check(config_error(env) == "LICTOR_REGISTRY_PEER_KEY is not one or two SHA-256 in lowercase hex", "a wrong key");
    }
    env["LICTOR_REGISTRY_PEER_KEY"] = key;
    env["LICTOR_REGISTRY_KEY_FILE"] = folder.write("empty", "");
    check(config_error(env) == "LICTOR_REGISTRY_KEY_FILE names no usable file", "an unusable file is named by its setting");
    env.erase("LICTOR_REGISTRY_KEY_FILE");
    check(config_error(env) == "LICTOR_REGISTRY_KEY_FILE is not set", "half a setting is an error, not a fall back");
}

void over_the_link(const Folder& folder, const lictor::proc::Env& env, Registry& registry) {
    reg::mount_registry(env);
    lictor::ConcordiaConfig cfg = lictor::load_concordia_config(env);
    auto client = std::make_shared<lictor::ConcordiaClient>(cfg);
    lictor::ConcordiaSessionRegister body;
    body.id = "lictor-a";
    body.provider = "claude";
    body.metadata = lictor::Json::object({{"load", 0.5}});
    client->register_session(body);
    check(client->event("lictor-a", {}).at("load").as_number() == 0.5, "bodies and answers keep fractions");
    const auto seen = registry.take();
    check(seen.size() == 2 && seen[0].first == 0x01 && !seen[0].second.find("secret") && seen[1].second.at("session").as_string() == "lictor-a" &&
              seen[1].second.at("secret").as_string() == "0123456789abcdef",
          "the session and its secret travel with each request");

    using Kind = lictor::ConcordiaError::Kind;
    const auto failure = [&](const std::string& method, const std::string& path) -> std::pair<int, std::optional<Kind>> {
        try {
            client->fetch_json(method, path, lictor::Json::object(), 2'000);
        } catch (const lictor::ConcordiaError& e) {
            return {e.status, e.kind};
        }
        return {0, std::nullopt};
    };
    check(failure("POST", "/v1/sessions/lictor-a/answer-question") == std::pair{409, std::optional(Kind::rejected)}, "a refusal keeps its meaning");
    check(failure("GET", "/v1/sessions/lictor-a/discord-channels") == std::pair{404, std::optional(Kind::rejected)}, "what it does not serve");
    check(failure("POST", "/v1/stat/lictor-a").second == Kind::outcome_unknown, "a broken answer leaves the outcome open");

    folder.write("auth", "expired");
    check(failure("POST", "/v1/sessions/lictor-a/event") == std::pair{401, std::optional(Kind::rejected)}, "a credential that has run out");
    folder.write("auth", kPass);
    check(failure("POST", "/v1/sessions/lictor-a/event").first == 0, "the renewed one is used at once");

    lictor::SessionChannel channel = lictor::open_session_channel(*client, "lictor-a", std::nullopt, {});
    std::vector<std::string> got;
    channel.attach({[&](const lictor::Json& m) { got.push_back(m.at("type").as_string()); }, [] {}});
    check(channel.wait_until_open(5'000), "the channel opens");
    for (int i = 0; i < 300 && got.size() < 2; ++i) lictor::rt::sleep_ms(10);
    check(got == std::vector<std::string>{"hello", "chat"}, "a delivery arrives");
    channel.close();

    registry.stop();
    lictor::rt::sleep_ms(200);
    check(failure("POST", "/v1/sessions/lictor-a/event").second == Kind::unavailable, "a stopped registry has done nothing");
}

}  // namespace

int main() {
    {
        const lictor::rt::JsScope js;
        const Keys registry_keys = make_keys();
        const Keys own_keys = make_keys();
        const std::string name = "lictor-test-" + lictor::str::uuid();
        const Folder folder;
        const lictor::proc::Env env{{"LICTOR_REGISTRY_SERVICE", "registry"},
                                    {"LICTOR_REGISTRY_LOCAL_NAME", name},
                                    {"LICTOR_REGISTRY_KEY_FILE", folder.write("key.pem", own_keys.private_key)},
                                    {"LICTOR_REGISTRY_PEER_KEY", celeritas::public_key_sha256(registry_keys.certificate).value_or("")},
                                    {"LICTOR_REGISTRY_AUTH_FILE", folder.write("auth", std::string(kPass) + "\n")}};
        operations();
        settings(folder, env);
        Registry registry(registry_keys, own_keys, name);
        over_the_link(folder, env, registry);
    }
    std::printf("%d checks, %d failures\n", lictor::tests::g_checks.load(), lictor::tests::g_failures.load());
    lictor::rt::exit_process(lictor::tests::g_failures == 0 ? 0 : 1);
}
