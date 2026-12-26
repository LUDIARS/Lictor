// Domain: session-coordination
#pragma once
// The service link (Celeritas) to a session registry. It carries the requests that Concordia takes
// over HTTP at /v1/sessions* and /v1/stat/*, in the same JSON (spec/interface/session-registry-client.md).
// Only the link process has it: it holds Lictor's key and credential, a Lictor never does.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/http.hpp"

namespace lictor::registry {

struct Authority {
    std::string service;
    std::string url;
    std::vector<std::string> keys;  // SHA-256 of its public key. Two while it changes its key.
};

struct RegistryOptions {
    std::string service;  // the registry's service code
    std::string url;      // wss://, on this PC too: the shared-memory route joins one account only
    Authority authority;  // it lists the registry's key and gives the credential
    std::string client_id;
    // Memory only: never log or return these.
    std::string client_secret;
    std::string private_key_pem;  // Ed25519
    std::function<void(const std::string&)> log;
};

class RegistryConfigError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// One operation of the registry's contract.
struct Call {
    std::uint16_t operation = 0;
    Json params;
    bool delivery = false;  // its answer is {seq, messages}, not a carried reply
};
// The operation behind an HTTP request to the registry's base; nullopt when it has none.
std::optional<Call> call_for(const std::string& path, const http::Request& req);
// The HTTP status that callers know for an error number of the contract.
int status_for(std::uint16_t error);

class RegistryLink {
public:
    // Opens the session with the authority in the background and keeps it. Throws RegistryConfigError
    // when the key cannot be used.
    explicit RegistryLink(RegistryOptions options);
    ~RegistryLink();
    RegistryLink(const RegistryLink&) = delete;
    RegistryLink& operator=(const RegistryLink&) = delete;

    // http::Transport. Thread-safe.
    http::Response request(const std::string& path, const http::Request& req) const;
    // SHA-256 of this side's public key, which the authority must know. Not a secret.
    const std::string& fingerprint() const;
    // Requests under way end at once.
    void stop();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace lictor::registry
