// Domain: session-coordination
// src/submit-watchdog.ts
#include "lictor/submit_watchdog.hpp"

#include <algorithm>
#include <memory>

#include "lictor/rt.hpp"

namespace lictor {

SubmitWatchdog create_submit_watchdog(SubmitWatchdogOptions opts) {
    struct State {
        SubmitWatchdogOptions opts;
        int max_retries = kDefaultSubmitWatchdogMaxRetries;
        std::optional<rt::TimerId> timer;
        bool armed = false;
        int retries = 0;
        std::int64_t first_armed_at = 0;
        SubmitWatchdogArmInfo last_info;

        void clear() {
            if (timer) {
                rt::clear_timer(*timer);
                timer.reset();
            }
        }
        void log(const std::string& msg) const {
            if (opts.log) opts.log(msg);
        }
        void give_up() {
            armed = false;
            SubmitWatchdogGiveUp info{last_info.source, last_info.chars, retries,
                                      std::max<std::int64_t>(0, opts.now() - first_armed_at)};
            log("submit watchdog: no user frame after " + std::to_string(retries) +
                " forced Enter(s); giving up (waited " + std::to_string(info.waited_ms) +
                "ms) — inject likely not submitted");
            try {
                if (opts.on_give_up) opts.on_give_up(info);
            } catch (...) {
                /* 通知は best-effort。 */
            }
        }
    };
    auto s = std::make_shared<State>();
    if (!opts.now) opts.now = [] { return rt::now_ms(); };
    if (opts.max_retries && *opts.max_retries > 0) s->max_retries = *opts.max_retries;
    s->opts = std::move(opts);

    // Weak self-reference so the timer callback can re-schedule.
    auto schedule = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weak_schedule = schedule;
    *schedule = [s, weak_schedule] {
        if (!s->armed || !(s->opts.timeout_ms > 0)) return;
        s->clear();
        s->timer = rt::set_timeout(s->opts.timeout_ms, [s, weak_schedule] {
            s->timer.reset();
            if (!s->armed) return;
            if (s->opts.paused && s->opts.paused()) {
                if (auto again = weak_schedule.lock()) (*again)();
                return;
            }
            if (s->retries >= s->max_retries) {
                s->give_up();
                return;
            }
            s->retries += 1;
            s->log("submit watchdog: no user frame " + std::to_string(s->opts.timeout_ms) +
                   "ms after inject; forcing Enter (" + std::to_string(s->retries) + "/" +
                   std::to_string(s->max_retries) + ")");
            try {
                s->opts.write("\r");
            } catch (...) {
                /* best-effort - pty may already be gone. */
            }
            if (auto again = weak_schedule.lock()) (*again)();
        });
    };

    SubmitWatchdog w;
    w.arm = [s, schedule](const std::optional<SubmitWatchdogArmInfo>& info) {
        if (!(s->opts.timeout_ms > 0)) return;
        if (!s->armed) s->first_armed_at = s->opts.now();
        s->armed = true;
        s->retries = 0;
        s->last_info = info.value_or(SubmitWatchdogArmInfo{});
        (*schedule)();
    };
    w.note_user_message = [s] {
        s->armed = false;
        s->retries = 0;
        s->clear();
    };
    w.stop = [s] {
        s->armed = false;
        s->clear();
    };
    return w;
}

}  // namespace lictor
