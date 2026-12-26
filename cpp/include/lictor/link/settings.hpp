// Domain: registry-link
#pragma once
// The link's settings file (spec/interface/registry-link.md). It names the files that hold the
// secrets; a secret in the settings themselves is refused as an unknown key.
#include <string>

#include "lictor/registry/registry_link.hpp"

namespace lictor::link {

struct LinkSettings {
    std::string pipe;
    std::string client;  // the account whose Lictors are served
    registry::RegistryOptions registry;
};

// Throws LinkError, which names the setting and never its value.
LinkSettings load_link_settings(const std::string& path);

}  // namespace lictor::link
