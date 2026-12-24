// Domain: session-coordination
#pragma once
// src/exit-deadline.ts: wait for cleanup, but exit after a deadline regardless.
#include <functional>
#include <string>

namespace lictor {

inline constexpr int kDefaultExitDeadlineMs = 10'000;

struct ExitDeadlineOptions {
    std::function<void()> cleanup;  // may throw; exit still happens
    std::function<void()> exit;     // called at most once
    int deadline_ms = kDefaultExitDeadlineMs;
    std::function<void(const std::string&)> warn;
};
void exit_after_cleanup(ExitDeadlineOptions options);

}  // namespace lictor
