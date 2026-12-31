// Domain: context-injection
#pragma once
// src/inject-report.ts: report dropped injects to Concordia's session_events.
#include <functional>
#include <optional>
#include <string>

#include "lictor/concordia_types.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

inline constexpr const char* kInjectDroppedKind = "lictor.inject.dropped";

// stage: "pre_attach" | "dispatch" | "startup_gate" | "question_gate" | "delivery"
// reason: "hold_queue_full" | "hold_expired" | "session_ending" | "pty_not_attached" | "delivery_failed" |
//         "duplicate_delivery" | "delivery_conflict"
struct InjectDrop {
    std::string stage;
    std::string reason;
    std::string event_type;
    std::optional<std::string> source;  // non-string sources are nullopt
    std::optional<double> chars;        // UTF-16 length of the body, nullopt when no body
};

struct InjectReportTarget {
    // client.event(sessionId, payload); may throw.
    std::function<void(const std::string&, const ConcordiaEventPayload&)> event;
    std::string session_id;
};

using InjectReporter = std::function<void(const std::string& kind, const Json& payload)>;

std::string log_safe_source(const std::optional<std::string>& source);

InjectReporter create_inject_reporter(std::function<std::optional<InjectReportTarget>()> target,
                                      std::string provider_name,
                                      std::function<void(const std::string&)> log = {});

Json inject_drop_payload(const InjectDrop& drop);

}  // namespace lictor
