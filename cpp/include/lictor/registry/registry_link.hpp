// Domain: session-coordination
#pragma once
// The service link (Celeritas) to a session registry on this PC. It carries the requests that
// Concordia takes over HTTP at /v1/sessions* and /v1/stat/*, in the same JSON
// (spec/interface/session-registry-client.md). Off unless LICTOR_REGISTRY_SERVICE is set.
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/http.hpp"
#include "lictor/process.hpp"

namespace lictor::registry {

struct RegistryOptions {
    std::string service;     // the registry's service code
    std::string local_name;  // its name on this PC; empty: the service code
    std::string private_key_pem;  // Ed25519; memory only: never log or return it
    // SHA-256 of the registry's public key, lowercase hex. Two while it changes its key.
    std::vector<std::string> peer_keys;
    std::string service_auth_file;  // holds the credential for the registry, renewed by someone else
};

class RegistryConfigError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// nullopt: no registry is set. Throws RegistryConfigError when it is set only halfway or a file
// cannot be read. The key and the credential come from files, so that no child inherits them. The
// credential lasts minutes (LUDIARS/Cernere spec/interface/service-link.md): it is read for each request.
std::optional<RegistryOptions> load_registry_options(const proc::Env& env);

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
    // Throws RegistryConfigError when the keys cannot be used. Connects at the first request.
    explicit RegistryLink(RegistryOptions options);
    ~RegistryLink();
    RegistryLink(const RegistryLink&) = delete;
    RegistryLink& operator=(const RegistryLink&) = delete;

    // http::Transport. Thread-safe.
    http::Response request(const std::string& path, const http::Request& req) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Carry the requests to kRegistryBase over a link made at the first of them.
void mount_registry(proc::Env env);

}  // namespace lictor::registry
