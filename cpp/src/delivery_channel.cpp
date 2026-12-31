// Domain: session-coordination
#include "lictor/delivery_channel.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "lictor/rt.hpp"

namespace lictor {

namespace {
constexpr int kLongestRetryMs = 30'000;
// The registry answers within wait_ms; past this much more, the connection is taken for lost.
constexpr int kAnswerSlackMs = 5'000;

struct Batch {
    std::int64_t seq = 0;
    std::vector<Json> messages;
};

enum class Outcome { received, failed, refused };

// Settled by the first answer of an attempt.
using Opened = rt::Deferred<bool>;
}  // namespace

// Everything here is touched only under the js lock.
struct DeliveryChannel::State {
    DeliveryChannelOptions options;
    bool closed = false;
    bool connected = false;
    std::int64_t after = 0;  // everything up to here has been handed over
    Opened opened;

    void settle(bool ok) {
        opened.resolve(ok);
        if (!ok) opened = Opened();
    }

    Outcome ask(Batch& out) const {
        http::Request req;
        req.method = "POST";
        req.body = js::stringify(Json::object({{"after", static_cast<double>(after)}, {"wait_ms", options.wait_ms}}));
        if (options.headers) req.headers = options.headers();
        req.timeout_ms = options.wait_ms + kAnswerSlackMs;
        try {
            const auto res = http::request(
                options.base_url + "/v1/sessions/" + str::encode_uri_component(options.session_id) + "/deliveries", req);
            // 404: the session has ended. A 401 may only mean that the credential is about to be renewed.
            if (res.status == 404) return Outcome::refused;
            if (!res.ok()) return Outcome::failed;
            const auto body = js::parse(res.body);
            const Json* seq = body && body->is_object() ? body->find("seq") : nullptr;
            const Json* messages = body && body->is_object() ? body->find("messages") : nullptr;
            if (!seq || !seq->is_number() || !messages || !messages->is_array()) return Outcome::failed;
            out.seq = static_cast<std::int64_t>(seq->as_number());
            for (const auto& m : messages->items()) {
                // Each travels as JSON text; a broken one is dropped, as on the WebSocket.
                if (auto parsed = m.is_string() ? js::parse(m.as_string()) : std::nullopt) out.messages.push_back(std::move(*parsed));
            }
            return Outcome::received;
        } catch (const std::exception&) {
            return Outcome::failed;
        }
    }

    void hand_over(const Json& message) const {
        if (!options.on_message) return;
        try {
            options.on_message(message);
        } catch (...) {
            // One message must not end the channel.
        }
    }
};

std::shared_ptr<DeliveryChannel> DeliveryChannel::open(DeliveryChannelOptions options) {
    auto state = std::make_shared<State>();
    state->options = std::move(options);
    rt::spawn([state] { run(state); });
    return std::shared_ptr<DeliveryChannel>(new DeliveryChannel(std::move(state)));
}

bool DeliveryChannel::when_open(int timeout_ms) const {
    if (state_->closed) return false;
    if (state_->connected) return true;
    const Opened opened = state_->opened;  // settle() may replace it while this waits
    return opened.get_for(std::max(timeout_ms, 0)).value_or(false);
}

void DeliveryChannel::close() {
    if (state_->closed) return;
    state_->closed = true;
    state_->settle(false);
}

void DeliveryChannel::run(const std::shared_ptr<State>& state) {
    int retry_ms = state->options.first_retry_ms;
    // A first question that does not wait: its answer says that the registry knows this session.
    const int wait_ms = std::exchange(state->options.wait_ms, 0);
    while (!state->closed) {
        Batch batch;
        const Outcome outcome = state->ask(batch);
        if (state->closed) return;
        if (outcome == Outcome::received) {
            if (!state->connected) {
                state->connected = true;
                state->options.wait_ms = wait_ms;
                retry_ms = state->options.first_retry_ms;
                state->settle(true);
                state->hand_over(Json::object({{"type", "hello"}, {"session_id", state->options.session_id}, {"registered", true}}));
            }
            // Already handed over: an answer that came twice, or a registry that ignored `after`.
            if (state->after > 0 && batch.seq <= state->after && !batch.messages.empty()) {
                std::fputs("lictor: ignored deliveries that had already arrived.\n", stderr);
                rt::sleep_ms(state->options.first_retry_ms);
                continue;
            }
            for (const auto& message : batch.messages) {
                if (state->closed) return;
                state->hand_over(message);
            }
            // Only now: a message handed over halfway through a crash is asked for again.
            state->after = std::max(state->after, batch.seq);
            continue;
        }
        const bool was_connected = std::exchange(state->connected, false);
        if (was_connected) state->opened = Opened();
        else state->settle(false);
        state->options.wait_ms = 0;
        if (was_connected && state->options.on_disconnect) state->options.on_disconnect();
        if (outcome == Outcome::refused) {
            state->closed = true;
            std::fputs("lictor: the session registry no longer knows this session; deliveries have stopped.\n", stderr);
            return;
        }
        rt::sleep_ms(retry_ms);
        retry_ms = std::min(retry_ms * 2, kLongestRetryMs);
    }
}

}  // namespace lictor
