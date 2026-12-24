// Domain: session-coordination
// src/graceful-exit.ts
#include "lictor/graceful_exit.hpp"

#include <cmath>
#include <memory>

#include "lictor/rt.hpp"

namespace lictor {

namespace {
// Math.round(ms / 1000)
std::string round_secs(std::int64_t ms) {
    return std::to_string(static_cast<long long>(std::floor(static_cast<double>(ms) / 1000.0 + 0.5)));
}
}  // namespace

GracefulExitHandle schedule_graceful_exit(GracefulExitOptions opts) {
    struct State {
        GracefulExitOptions opts;
        std::int64_t idle_ms = 0;
        std::int64_t max_wait_ms = 0;
        std::int64_t requested_at = 0;
        bool killed = false;
        std::optional<std::uint64_t> handle;
    };
    auto s = std::make_shared<State>();
    s->idle_ms = opts.idle_ms.value_or(300'000);
    s->max_wait_ms = opts.max_wait_ms.value_or(1'800'000);
    const int check_ms = opts.check_ms.value_or(30'000);
    if (!opts.now) opts.now = [] { return rt::now_ms(); };
    if (!opts.set_interval_fn) {
        opts.set_interval_fn = [](std::function<void()> fn, int ms) { return rt::set_interval(ms, std::move(fn)); };
    }
    if (!opts.clear_interval_fn) opts.clear_interval_fn = [](std::uint64_t h) { rt::clear_timer(h); };
    if (!opts.log) opts.log = [](const std::string&) {};
    s->opts = std::move(opts);
    s->requested_at = s->opts.now();

    auto stop = [s] {
        if (s->handle) {
            s->opts.clear_interval_fn(*s->handle);
            s->handle.reset();
        }
    };

    auto tick = [s, stop] {
        if (s->killed) return;
        const std::int64_t t = s->opts.now();
        // Unknown activity → treat the request time as the baseline.
        const std::int64_t last_act = s->opts.last_activity_ms().value_or(s->requested_at);
        const std::int64_t idle_for = t - last_act;
        const std::int64_t waited_for = t - s->requested_at;
        if (idle_for >= s->idle_ms || waited_for >= s->max_wait_ms) {
            s->killed = true;
            stop();
            const std::string reason =
                idle_for >= s->idle_ms ? "idle " + round_secs(idle_for) + "s" : "max-wait " + round_secs(waited_for) + "s";
            s->opts.log("graceful-exit: killing wrapped process (" + reason + ")");
            s->opts.kill();
        }
    };

    s->opts.log("graceful-exit: deferred kill armed (idle=" + round_secs(s->idle_ms) + "s, max=" +
                round_secs(s->max_wait_ms) + "s)");
    s->handle = s->opts.set_interval_fn(tick, check_ms);

    return {[s, stop] {
                s->killed = true;
                stop();
            },
            tick};
}

}  // namespace lictor
