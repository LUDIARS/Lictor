// Domain: session-coordination
#include "lictor/session_event_relay.hpp"

#include <algorithm>
#include <deque>
#include <utility>

#include "lictor/rt.hpp"

namespace lictor {

namespace {

// Delivery events handled only when addressed to this session, and the field naming the target.
const char* delivery_target_field(const std::string& type) {
    if (type == "session.inject") return "target_session_id";
    if (type == "session.stop") return "target_session_id";
    if (type == "question.answered") return "target_session_id";
    if (type == "taskflow.completion_detected") return "session_id";
    return nullptr;
}

struct Delivery {
    Json message;
    std::string event_type;
};

struct HeldDelivery {
    Delivery d;
    std::int64_t received_at = 0;
};

class Relay final : public SessionEventRelay, public std::enable_shared_from_this<Relay> {
public:
    explicit Relay(SessionEventRelayOptions o) : opts_(std::move(o)) {
        if (!opts_.now) opts_.now = [] { return rt::now_ms(); };
        max_held_ = opts_.max_held.value_or(kDefaultMaxHeldEvents);
        max_held_ms_ = opts_.max_held_ms.value_or(kDefaultMaxHeldMs);
    }

    void receive(const Json& message) override {
        if (stopped_) {
            if (auto late = as_delivery(message)) drop(*late, "session_ending", "dispatch");
            return;
        }
        if (sink_) {
            forward(message);
            return;
        }
        if (message.is_object() && message.at("type") == Json("hello")) {
            hello_ = message;
            return;
        }
        auto delivery = as_delivery(message);
        if (!delivery) return;
        if (std::cmp_greater_equal(held_.size(), max_held_)) {
            HeldDelivery oldest = std::move(held_.front());
            held_.pop_front();
            drop(oldest.d, "hold_queue_full");
        }
        held_.push_back(HeldDelivery{*delivery, opts_.now()});
        schedule_expiry();
        log("session event relay: holding " + delivery->event_type + " until dispatch is ready (held=" +
            std::to_string(held_.size()) + ")");
    }

    void disconnected() override {
        if (sink_) {
            if (sink_->on_disconnect) sink_->on_disconnect();
        } else {
            // A dropped connection's hello is stale; a reconnect sends a new one.
            hello_.reset();
        }
    }

    void attach(SessionEventSink next) override {
        if (stopped_) return;
        expire();
        clear_expiry();
        sink_ = std::move(next);
        if (hello_) forward(*hello_);
        hello_.reset();
        std::deque<HeldDelivery> items;
        items.swap(held_);
        if (!items.empty())
            log("session event relay: dispatch ready; releasing " + std::to_string(items.size()) + " held event(s)");
        for (const auto& item : items) forward(item.d.message);
    }

    void stop() override {
        if (stopped_) return;
        stopped_ = true;
        clear_expiry();
        hello_.reset();
        sink_.reset();
        std::deque<HeldDelivery> items;
        items.swap(held_);
        for (const auto& item : items) drop(item.d, "session_ending");
    }

private:
    void log(const std::string& m) const {
        if (opts_.log) opts_.log(m);
    }

    std::optional<Delivery> as_delivery(const Json& message) const {
        if (!message.is_object()) return std::nullopt;
        const Json* type = message.find("type");
        if (!type || !type->is_string()) return std::nullopt;
        const char* field = delivery_target_field(type->as_string());
        if (!field) return std::nullopt;
        const Json* target = message.find(field);
        if (!target || *target != Json(opts_.session_id)) return std::nullopt;
        return Delivery{message, type->as_string()};
    }

    void drop(const Delivery& delivery, const std::string& reason, const std::string& stage = "pre_attach") {
        const Json* body = delivery.message.find(delivery.event_type == "question.answered" ? "answer_text" : "text");
        log("session event relay: dropped " + delivery.event_type + " (reason=" + reason + ")");
        try {
            InjectDrop d;
            d.stage = stage;
            d.reason = reason;
            d.event_type = delivery.event_type;
            if (const Json* s = delivery.message.find("source"); s && s->is_string()) d.source = s->as_string();
            if (body && body->is_string()) d.chars = static_cast<double>(str::utf16_length(body->as_string()));
            if (opts_.on_drop) opts_.on_drop(d);
        } catch (...) {
            // best-effort
        }
    }

    void clear_expiry() {
        if (expiry_timer_) rt::clear_timer(expiry_timer_);
        expiry_timer_ = 0;
    }

    void expire() {
        clear_expiry();
        while (!held_.empty() && opts_.now() - held_.front().received_at >= max_held_ms_) {
            HeldDelivery oldest = std::move(held_.front());
            held_.pop_front();
            drop(oldest.d, "hold_expired");
        }
        schedule_expiry();
    }

    void schedule_expiry() {
        if (expiry_timer_ || held_.empty()) return;
        const auto delay = std::max<std::int64_t>(0, held_.front().received_at + max_held_ms_ - opts_.now());
        std::weak_ptr<Relay> weak = weak_from_this();
        expiry_timer_ = rt::set_timeout(static_cast<int>(delay), [weak] {
            if (auto self = weak.lock()) self->expire();
        });
    }

    void forward(const Json& message) {
        try {
            if (sink_ && sink_->on_message) sink_->on_message(message);
        } catch (const std::exception& e) {
            log(std::string("session event relay: dispatch failed: ") + e.what());
            if (auto delivery = as_delivery(message)) drop(*delivery, "delivery_failed", "dispatch");
        }
    }

    SessionEventRelayOptions opts_;
    int max_held_ = kDefaultMaxHeldEvents;
    int max_held_ms_ = kDefaultMaxHeldMs;
    std::deque<HeldDelivery> held_;
    std::optional<Json> hello_;
    std::optional<SessionEventSink> sink_;
    bool stopped_ = false;
    rt::TimerId expiry_timer_ = 0;
};

}  // namespace

std::shared_ptr<SessionEventRelay> create_session_event_relay(SessionEventRelayOptions opts) {
    return std::make_shared<Relay>(std::move(opts));
}

}  // namespace lictor
