// Domain: registry-link
#pragma once
// A Lictor's side of the link. It hands the requests about its session to the link, which holds the
// key and the credential of Lictor and passes them on (spec/interface/registry-link.md). Nothing
// secret of the service is ever in this process.
#include <string>

#include "lictor/http.hpp"
#include "lictor/process.hpp"

namespace lictor::link {

struct LinkTarget {
    std::string registry;  // the registry's service code
    std::string pipe;
    std::string account;  // the account that the link runs as; nobody else is spoken to
};

// Throws LinkError when the settings are missing or name no other account than this one.
LinkTarget load_link_target(const proc::Env& env);

// http::Transport over the link. Thread-safe.
http::Response request_over_link(const LinkTarget& target, const std::string& path, const http::Request& req);

// Carries the requests to kRegistryBase, when the settings ask for a registry.
void mount_link(proc::Env env);

}  // namespace lictor::link
