// Domain: permission-governance
#pragma once
// src/permission-audit-report.ts
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct AuditGroup {
    std::string tool;
    std::string key;
    int count = 0;
    std::vector<std::string> evasion;
    std::string sample;
};

struct AuditSummary {
    std::size_t total = 0;
    std::size_t auto_allowed = 0;
    std::size_t prompted = 0;
    std::vector<AuditGroup> unruled;
    std::vector<AuditGroup> evasive;
};

std::string group_label(const AuditGroup& group);
// Entries are kept as parsed JSON (the TS casts JSON.parse output).
std::vector<Json> parse_audit_lines(const std::string& raw);
std::string group_key(const Json& entry);
AuditSummary summarize_audit(std::span<const Json> entries);
std::string format_audit_summary(const AuditSummary& summary);
// `lictor cli permission-audit [--date YYYY-MM-DD] [--file <path>]`
std::string report_permission_audit(std::span<const std::string> args);
std::string report_audit_file(const std::string& path);

}  // namespace lictor
