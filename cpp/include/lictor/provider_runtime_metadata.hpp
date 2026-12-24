// Domain: session-coordination
#pragma once
// src/provider-runtime-metadata.ts: --model / --effort from the provider args.
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct ProviderRuntimeMetadata {
    std::optional<std::string> model;
    std::optional<std::string> effort;
    // Key order of the TS object = order of first assignment.
    bool effort_first = false;
    Json to_json() const;  // { model?, effort? } or { effort?, model? }
};

ProviderRuntimeMetadata provider_runtime_metadata(const std::string& provider_name, const std::vector<std::string>& args);

}  // namespace lictor
