// Domain: session-coordination
#include "lictor/session_channel.hpp"

#include "lictor/delivery_channel.hpp"

namespace lictor {

SessionChannel open_session_channel(ConcordiaClient& client, const std::string& session_id,
                                    const std::optional<std::string>& enrollment, SessionEventRelayOptions options) {
    options.session_id = session_id;
    auto relay = create_session_event_relay(std::move(options));
    SessionChannel ch;
    ch.attach = [relay](SessionEventSink sink) { relay->attach(std::move(sink)); };
    if (!client.cfg.registry_url.empty()) {
        DeliveryChannelOptions o;
        o.base_url = client.cfg.registry_url;
        o.session_id = session_id;
        o.headers = [auth = client.session_auth_headers()] { return auth; };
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
