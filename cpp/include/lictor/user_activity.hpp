// Domain: transcript-observation
#pragma once
// src/user-activity.ts: debounced "the human typed" signal.
#include <cstdint>
#include <functional>

namespace lictor {

struct UserActivitySignalDeps {
    std::function<void()> send;
    std::function<std::int64_t()> now;  // default rt::now_ms
    int debounce_ms = 2000;
};
std::function<void()> create_user_activity_signal(UserActivitySignalDeps deps);

}  // namespace lictor
