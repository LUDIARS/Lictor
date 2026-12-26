// Domain: session-coordination
#pragma once
// src/submit-watchdog.ts
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace lictor {

inline constexpr int kDefaultSubmitWatchdogMaxRetries = 5;

struct SubmitWatchdogArmInfo {
    std::optional<std::string> source;
    std::optional<double> chars;
};

struct SubmitWatchdogGiveUp {
    std::optional<std::string> source;
    std::optional<double> chars;
    int retries = 0;
    std::int64_t waited_ms = 0;
};

struct SubmitWatchdog {
    std::function<void(const std::optional<SubmitWatchdogArmInfo>&)> arm;  // call right after submitInject
    std::function<void()> note_user_message;
    std::function<void()> stop;
};

struct SubmitWatchdogOptions {
    std::function<void(std::string_view)> write;  // Enter sink (ctx.ptyWriter)
    std::function<bool()> paused;                 // true: no Enter and no retry counted (a permission dialog is open)
    int timeout_ms = 0;                           // disabled when <= 0
    std::optional<int> max_retries;               // <= 0 / unset: default
    std::function<void(const SubmitWatchdogGiveUp&)> on_give_up;
    std::function<void(const std::string&)> log;
    std::function<std::int64_t()> now;
};

SubmitWatchdog create_submit_watchdog(SubmitWatchdogOptions opts);

}  // namespace lictor
