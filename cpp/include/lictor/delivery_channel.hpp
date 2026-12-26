// Domain: session-coordination
#pragma once
// The messages meant for this session when it is registered at a registry that cannot push: ask for
// the next ones, wait, ask again (spec/interface/session-registry-client.md).
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/http.hpp"

namespace lictor {

struct DeliveryChannelOptions {
    std::string base_url;  // ConcordiaConfig::registry_url
    std::string session_id;
    http::HeaderProvider headers;
    // Under the js lock, one after another. The first is {type: "hello"}, once per connection.
    WsMessageHandler on_message;
    std::function<void()> on_disconnect;
    int wait_ms = 10'000;       // how long the registry may hold one request
    int first_retry_ms = 1'000;  // doubled up to 30 s
};

class DeliveryChannel {
public:
    // Starts asking at once, on a thread of its own.
    static std::shared_ptr<DeliveryChannel> open(DeliveryChannelOptions options);
    // true once the registry answered; false when the attempt failed, the channel closed, or after timeout_ms.
    bool when_open(int timeout_ms) const;
    // Nothing is handed over after this. The request under way is left to end by itself.
    void close();

private:
    struct State;
    explicit DeliveryChannel(std::shared_ptr<State> state) : state_(std::move(state)) {}
    static void run(const std::shared_ptr<State>& state);
    std::shared_ptr<State> state_;
};

}  // namespace lictor
