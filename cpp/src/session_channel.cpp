// Domain: session-coordination
#include "lictor/session_channel.hpp"

#include "lictor/delivery_channel.hpp"

namespace lictor {

SessionChannel open_session_channel(ConcordiaClient& client, const std::string& session_id,
                                    const std::optional<std::string>& enrollment, SessionEventRelayOptions options,
                                    DeliveryGuard fallback) {
    options.session_id = session_id;
    const auto drop = options.on_drop;
    auto relay = create_session_event_relay(std::move(options));
    SessionChannel ch;
    ch.attach = [relay](SessionEventSink sink) { relay->attach(std::move(sink)); };
    if (!client.cfg.registry_url.empty()) {
        const auto registration = client.registered_provider(session_id);
        if (registration.expired())
            throw ConcordiaError(ConcordiaError::Kind::rejected, "no matching registry session");
        // Check at dispatch, after any pre-attach hold. Observations and permission
        // answers do not depend on an input adapter.
        ch.attach = [relay, registration, session_id, fallback, drop](SessionEventSink sink) {
            auto forward = std::move(sink.on_message);
            sink.on_message = [registration, session_id, fallback, drop, forward](const Json& event) {
                auto provider = registration.lock();
                if (!provider || !forward) return;
                const auto* type = event.is_object() ? event.find("type") : nullptr;
                if (type && *type == Json("session.inject")) {
                    const auto result = fallback.reserve(session_id, *provider, event);
                    provider.reset();
                    if (result != DeliveryDecision::reserved || registration.expired()) {
                        if (drop) drop({"delivery", result == DeliveryDecision::duplicate ? "duplicate_delivery" :
                                      result == DeliveryDecision::conflict ? "delivery_conflict" :
                                      result == DeliveryDecision::unavailable ? "ledger_unavailable" : "input_not_authorized",
                                      "session.inject", std::nullopt, std::nullopt});
                        return;
                    }
                }
                forward(event);
            };
            relay->attach(std::move(sink));
        };
        DeliveryChannelOptions o;
        o.base_url = client.cfg.registry_url;
        o.session_id = session_id;
        o.headers = [auth = client.session_auth_headers(session_id)] { return auth; };
        o.on_message = [relay](const Json& m) { relay->receive(m); };
        o.on_disconnect = [relay] { relay->disconnected(); };
        auto deliveries = DeliveryChannel::open(std::move(o));
        ch.wait_until_open = [deliveries](int timeout_ms) { return deliveries->when_open(timeout_ms); };
        ch.close = [relay, deliveries] {
            relay->stop();
            deliveries->close();
        };
        return ch;
    }
    auto liveness = client.open_liveness(
        session_id, enrollment, [relay](const Json& m) { relay->receive(m); }, [relay] { relay->disconnected(); });
    ch.wait_until_open = [liveness](int timeout_ms) { return liveness->when_open(timeout_ms); };
    ch.close = [relay, liveness] {
        relay->stop();
        liveness->close();
    };
    return ch;
}

}  // namespace lictor
