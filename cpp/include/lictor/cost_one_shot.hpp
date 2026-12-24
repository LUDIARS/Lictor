// Domain: transcript-observation
#pragma once
// src/cost-one-shot.ts. Payloads are Json objects (CostOneShotPayload).
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

std::string cost_one_shot_queue_path(const proc::Env& env);

struct CostOneShotResult {
    bool ok = false;
    bool queued = false;
    std::optional<std::string> error;
};
CostOneShotResult send_cost_one_shot(const Json& payload, const std::optional<proc::Env>& env = std::nullopt);
void queue_cost_one_shot(const Json& payload, const std::optional<proc::Env>& env = std::nullopt);

struct CostFlushResult {
    int flushed = 0;
    int remaining = 0;
};
CostFlushResult flush_cost_one_shot_queue(const std::optional<proc::Env>& env = std::nullopt);

}  // namespace lictor
