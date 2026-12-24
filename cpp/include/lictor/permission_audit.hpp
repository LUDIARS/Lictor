// Domain: permission-governance
#pragma once
// src/permission-audit.ts
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/permission_rules.hpp"

namespace lictor {

// outcome: "auto-allowed" | "prompted" | "answered-remote" | "notification-unmatched"
//        | "notification-unknown" | "post-failed"
struct PermissionAuditEntry {
    std::string ts;
    std::optional<std::string> session_id;
    std::string cwd;
    std::string tool;
    std::string summary;
    std::optional<std::string> permission_mode;
    std::string outcome;
    std::string request_id;
    std::optional<RuleMatch> rule;
    std::vector<std::string> evasion;
    std::optional<std::string> message;
    std::optional<std::string> decision;
    Json to_json() const;  // same key order as the TS object literal
};

struct PermissionAuditWriter {
    std::function<void(const PermissionAuditEntry&)> write;
    std::optional<std::string> path;  // diagnostics only
};

// tool_input nullopt = undefined.
std::string summarize_tool_input(const std::string& tool_name, const std::optional<Json>& tool_input);
// <dir>/permission-audit-YYYY-MM-DD.jsonl (UTC date of epoch ms).
std::string audit_path(const std::string& dir, std::int64_t date_ms);
// Appends JSONL; a no-op writer (path nullopt) when the dir cannot be created.
PermissionAuditWriter create_permission_audit_writer(const std::string& dir,
                                                     std::function<std::int64_t()> now = {});

}  // namespace lictor
