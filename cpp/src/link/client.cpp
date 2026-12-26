// Domain: registry-link
#include "lictor/link/client.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

#include "lictor/concordia.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/link/message.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"
#include "lictor/session_secret.hpp"

namespace lictor::link {

namespace {

constexpr const char* kPipeEnv = "LICTOR_REGISTRY_LINK";
constexpr const char* kAccountEnv = "LICTOR_REGISTRY_LINK_ACCOUNT";
constexpr std::chrono::milliseconds kConnectWithin{5'000};
constexpr std::chrono::milliseconds kDefaultWait{10'000};
// The link keeps to the caller's limit itself; this covers the way there and back.
constexpr std::chrono::milliseconds kMargin{3'000};

std::string value_of(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    return it == env.end() ? std::string() : str::trim(it->second);
}

std::string header(const http::Request& req, std::string_view name) {
    const auto it = std::ranges::find(req.headers, name, &std::pair<std::string, std::string>::first);
    return it == req.headers.end() ? std::string() : it->second;
}

}  // namespace

LinkTarget load_link_target(const proc::Env& env) {
    LinkTarget out;
    out.registry = value_of(env, kRegistryServiceEnv);
    if (out.registry.empty()) throw LinkError(std::string(kRegistryServiceEnv) + " is not set");
    out.pipe = value_of(env, kPipeEnv);
    if (out.pipe.empty()) out.pipe = default_pipe_name();
    const std::string name = value_of(env, kAccountEnv);
    if (name.empty()) throw LinkError(std::string(kAccountEnv) + " is not set");
    const auto account = account_of(name);
    if (!account) throw LinkError(std::string(kAccountEnv) + " names no account of this PC");
    // The programs that Lictor runs have its account: a link that shares it could keep nothing from them.
    if (*account == own_account()) throw LinkError(std::string(kAccountEnv) + " is the account that Lictor runs as");
    out.account = *account;
    return out;
}

http::Response request_over_link(const LinkTarget& target, const std::string& path, const http::Request& req) {
    const auto wait = req.timeout_ms > 0 ? std::chrono::milliseconds(req.timeout_ms) : kDefaultWait;
    const auto greeted_by = Clock::now() + std::min(wait, kConnectWithin);
    const auto not_sent = [](const std::string& why) { return http::NetworkError("the registry link " + why, false); };

    const std::unique_ptr<Stream> stream = connect_to(target.pipe, greeted_by);
    if (!stream) throw not_sent("is not running");
    // Anyone could have taken the name before the link did. Checked before a word is said.
    if (stream->account() != target.account) throw not_sent("does not run as the account that was set");
    char greeting = 0;
    if (!stream->write(std::string_view(&kVersionByte, 1), greeted_by) || !stream->read(&greeting, 1, greeted_by))
        throw not_sent("does not serve this program");
    if (greeting != kWelcome) throw not_sent(greeting == kFull ? "is busy" : "speaks another version");

    const RequestFrame frame{.registry = target.registry,
                             .method = req.method,
                             .path = path,
                             .session = header(req, kSessionIdHeader),
                             .secret = header(req, kSessionSecretHeader),
                             .body = req.body.value_or(""),
                             .timeout_ms = static_cast<int>(wait.count())};
    if (frame.body.size() > kMaxRequestBytes) return {413, js::stringify(Json::object({{"error", "too_large"}, {"message", "the request is too large for the registry link"}})), {}};
    const auto answered_by = Clock::now() + wait + kMargin;
    if (!send(*stream, frame, answered_by)) throw http::NetworkError("the registry link closed during the request");
    auto reply = read_reply(*stream, answered_by);
    if (!reply) throw http::NetworkError("the registry link did not answer");
    if (reply->status == 0) throw http::NetworkError(reply->reason, reply->maybe_sent);
    return {reply->status, std::move(reply->body), {}};
}

void mount_link(proc::Env env) {
    if (value_of(env, kRegistryServiceEnv).empty()) return;
    struct Lazy {
        std::mutex mu;
        proc::Env env;
        std::optional<LinkTarget> target;
    };
    auto lazy = std::make_shared<Lazy>();
    lazy->env = std::move(env);
    http::mount(kRegistryBase, [lazy](const std::string& path, const http::Request& req) {
        LinkTarget target;
        try {
            std::lock_guard lock(lazy->mu);
            if (!lazy->target) lazy->target = load_link_target(lazy->env);
            target = *lazy->target;
        } catch (const LinkError& e) {
            throw http::NetworkError(e.what(), false);
        }
        return request_over_link(target, path, req);
    });
}

}  // namespace lictor::link
