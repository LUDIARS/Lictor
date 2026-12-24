// Domain: context-injection
#pragma once
// src/pending-stat-instructions.ts
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

inline constexpr const char* kPendingStatInstructionsPath = "/v1/pending-tasks/stat-collect/";

// Retains only recent periodic instructions delivered to this wrapper.
class PendingStatInstructions {
public:
    // task: a PendingTask object. Returns the id when retained.
    std::optional<std::string> remember(const Json& task);
    std::optional<std::string> get(const std::string& id) const;

private:
    std::vector<std::pair<std::string, std::string>> entries_;  // insertion order (Map)
};

}  // namespace lictor
