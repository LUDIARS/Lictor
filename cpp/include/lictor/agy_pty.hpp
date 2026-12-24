// Domain: transcript-observation
#pragma once
// src/agy-pty.ts — private agy CLI log + OSC 7501 terminal status.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

struct AgyLaunch {
    std::string log_path;
    std::int64_t spawned_at = 0;
    std::string dir;  // the mkdtemp directory holding the log
    // Remove the log and its directory (best-effort).
    void dispose() const;
};

// A private CLI log is proof of which conversation this particular PTY opened.
// Prepends --log-file=<tmp>/agy.log to args and defaults AGY_CLI_OSC7501* in
// env. nullopt (args untouched) when the flags already name a log file.
std::optional<AgyLaunch> prepare_agy_launch(std::vector<std::string>& args, proc::Env& env);

// "working" | "done" | "error" | "idle" | "blocked"
using AgyTerminalState = std::string;

// Decode OSC 7501 status across PTY chunks without retaining TUI text.
class AgyTerminalStatus {
public:
    // data: UTF-8 PTY output.
    void push(const std::string& data, const std::function<void(const AgyTerminalState&)>& on_state);

private:
    std::u16string remainder_;
};

}  // namespace lictor
