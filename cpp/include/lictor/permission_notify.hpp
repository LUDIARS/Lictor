// Domain: permission-governance
#pragma once
// src/permission-notify.ts
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

struct NotificationClassification {
    std::string kind;                      // "permission" | "idle" | "unknown"
    std::optional<std::string> tool_name;  // null when not readable
};

NotificationClassification classify_notification(const Json& message);

}  // namespace lictor
