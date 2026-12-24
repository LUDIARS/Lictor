// Domain: session-coordination
#pragma once
// src/session-event-relay.ts: hold delivery events that arrive before dispatch is ready.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/inject_report.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

inline constexpr int kDefaultMaxHeldEvents = 50;
inline constexpr int kDefaultMaxHeldMs = 120000;

struct SessionEventSink {
    std::function<void(const Json&)> on_message;
    std::function<void()> on_disconnect;  // optional
};

struct SessionEventRelayOptions {
    std::string session_id;
    std::function<void(const InjectDrop&)> on_drop;
    std::optional<int> max_held;
    std::optional<int> max_held_ms;
    std::function<std::int64_t()> now;           // default rt::now_ms
    std::function<void(const std::string&)> log;  // optional
};

class SessionEventRelay {
public:
    virtual ~SessionEventRelay() = default;
    virtual void receive(const Json& message) = 0;
    virtual void disconnected() = 0;
    virtual void attach(SessionEventSink sink) = 0;
    virtual void stop() = 0;
};

std::shared_ptr<SessionEventRelay> create_session_event_relay(SessionEventRelayOptions opts);

}  // namespace lictor
