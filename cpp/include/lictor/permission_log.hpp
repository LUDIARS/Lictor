// Domain: permission-governance
#pragma once
// src/permission-log.ts
#include <optional>
#include <string>

namespace lictor {

// action: "deferred" | "posted-immediately" | "answered" | "post-failed"
struct PermissionLogEntry {
    std::string action;
    std::string request_id;
    std::string tool_name;
    double deferred_ms = 0;
    std::optional<std::string> error;
};

// One JSON line {"event":"permission-check",...} on stderr. Never throws.
void write_permission_log(const PermissionLogEntry& entry);

}  // namespace lictor
