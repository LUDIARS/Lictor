// Domain: permission-governance
#pragma once
// src/permission-pending.ts
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct PermissionObservation {
    std::string request_id;
    std::string tool_name;
    std::optional<Json> tool_input;  // nullopt = undefined
    std::optional<std::string> permission_mode;
    std::int64_t at = 0;
    std::optional<std::string> tool_use_id = std::nullopt;  // absent when Claude's hook does not pass it
};

struct PendingBufferOptions {
    std::optional<std::size_t> max_entries;  // default 32
    std::optional<std::int64_t> ttl_ms;      // default 120000
    std::function<std::int64_t()> now;       // default Date.now
};

class PermissionPendingBuffer {
public:
    explicit PermissionPendingBuffer(PendingBufferOptions options = {});
    std::size_t size() const { return entries_.size(); }
    // observation.at is used as is when given (`at` set), else now().
    PermissionObservation record(PermissionObservation observation, std::optional<std::int64_t> at = std::nullopt);
    // Newest first: the first unconsumed entry whose tool name matches (any when
    // tool_name is nullopt). Expired entries are dropped.
    std::optional<PermissionObservation> take(const std::optional<std::string>& tool_name);
    void clear() { entries_.clear(); }

private:
    std::vector<PermissionObservation> entries_;
    std::size_t max_entries_;
    std::int64_t ttl_ms_;
    std::function<std::int64_t()> now_;
};

}  // namespace lictor
