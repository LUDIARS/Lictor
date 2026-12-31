// Domain: session-coordination
#pragma once
// src/session-channel.ts: one Concordia WebSocket per registered session, or the delivery requests
// when the session is registered elsewhere.
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/delivery_guard.hpp"
#include "lictor/session_event_relay.hpp"

namespace lictor {

class SessionChannel {
public:
    std::function<bool(int timeout_ms)> wait_until_open;
    std::function<void(SessionEventSink)> attach;
    std::function<void()> close;
};

// options.session_id is ignored (session_id wins), as in the TS Omit<>.
SessionChannel open_session_channel(ConcordiaClient& client, const std::string& session_id,
                                    const std::optional<std::string>& enrollment, SessionEventRelayOptions options,
                                    DeliveryGuard fallback = {});

}  // namespace lictor
