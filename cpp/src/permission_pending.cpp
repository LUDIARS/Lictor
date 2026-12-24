// Domain: permission-governance
// src/permission-pending.ts
#include "lictor/permission_pending.hpp"

#include "lictor/rt.hpp"

namespace lictor {

namespace {
constexpr std::size_t kDefaultMaxEntries = 32;
constexpr std::int64_t kDefaultTtlMs = 120'000;
}  // namespace

PermissionPendingBuffer::PermissionPendingBuffer(PendingBufferOptions options)
    : max_entries_(options.max_entries.value_or(kDefaultMaxEntries)),
      ttl_ms_(options.ttl_ms.value_or(kDefaultTtlMs)),
      now_(options.now ? std::move(options.now) : std::function<std::int64_t()>([] { return rt::now_ms(); })) {}

PermissionObservation PermissionPendingBuffer::record(PermissionObservation observation, std::optional<std::int64_t> at) {
    observation.at = at ? *at : now_();
    entries_.push_back(observation);
    while (entries_.size() > max_entries_) entries_.erase(entries_.begin());
    return observation;
}

std::optional<PermissionObservation> PermissionPendingBuffer::take(const std::optional<std::string>& tool_name) {
    const std::int64_t cutoff = now_() - ttl_ms_;
    for (std::size_t n = entries_.size(); n > 0; --n) {
        const std::size_t i = n - 1;
        if (entries_[i].at < cutoff) {
            // これより前は全て期限切れ。 まとめて捨てる。
            entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(i + 1));
            return std::nullopt;
        }
        if (!tool_name || entries_[i].tool_name == *tool_name) {
            PermissionObservation entry = entries_[i];
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            return entry;
        }
    }
    return std::nullopt;
}

}  // namespace lictor
