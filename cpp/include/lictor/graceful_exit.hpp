// Domain: session-coordination
#pragma once
// src/graceful-exit.ts — defer killing the wrapped AI process until it goes quiet.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace lictor {

struct GracefulExitOptions {
    // Epoch-ms of the last transcript write, or nullopt when unknown.
    std::function<std::optional<std::int64_t>()> last_activity_ms;
    // Terminate the wrapped process. Called at most once.
    std::function<void()> kill;
    std::optional<std::int64_t> idle_ms;      // default 300000
    std::optional<std::int64_t> max_wait_ms;  // default 1800000
    std::optional<int> check_ms;              // default 30000
    std::function<std::int64_t()> now;        // default Date.now
    // Injectable timers (tests). Default rt::set_interval / rt::clear_timer.
    std::function<std::uint64_t(std::function<void()>, int)> set_interval_fn;
    std::function<void(std::uint64_t)> clear_interval_fn;
    std::function<void(const std::string&)> log;
};

struct GracefulExitHandle {
    std::function<void()> cancel;
    std::function<void()> tick;
};

GracefulExitHandle schedule_graceful_exit(GracefulExitOptions opts);

}  // namespace lictor
