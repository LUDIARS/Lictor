// Domain: permission-governance
// src/permission-log.ts
#include "lictor/permission_log.hpp"

#include <cstdio>

#include "lictor/jsutil.hpp"

namespace lictor {

void write_permission_log(const PermissionLogEntry& entry) {
    try {
        Json line = Json::object({{"event", "permission-check"},
                                  {"action", entry.action},
                                  {"request_id", entry.request_id},
                                  {"tool_name", entry.tool_name},
                                  {"deferred_ms", entry.deferred_ms}});
        if (entry.error) line.set("error", *entry.error);
        const std::string text = js::stringify(line) + "\n";
        std::fwrite(text.data(), 1, text.size(), stderr);
        std::fflush(stderr);
    } catch (...) {
        // Local audit logging must not interfere with the permission path.
    }
}

}  // namespace lictor
