// Domain: session-coordination
#pragma once
// src/working-target-relay.ts
#include <optional>
#include <string>

#include "lictor/concordia.hpp"

namespace lictor {

struct WorkingTargetRelayResult {
    bool ok = false;
    Json registration;  // ok
    int status = 0;     // !ok
    std::string error;  // !ok
};

WorkingTargetRelayResult relay_working_target(ConcordiaClient* client, const std::optional<std::string>& session_id,
                                              const std::string& repo, const std::optional<std::string>& branch);

}  // namespace lictor
