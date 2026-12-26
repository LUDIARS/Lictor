// Domain: context-injection
#pragma once
// src/startup-inject-gate.ts — hold injects until the wrapped TUI is ready.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace lictor {

// source: string | null | undefined in the TS; nullopt covers both.
using InjectSource = std::optional<std::string>;

struct StartupInjectDrop {
    std::string reason;  // "hold_queue_full" | "session_ending" | "delivery_failed"
    InjectSource source;
    std::size_t chars = 0;  // UTF-16 length of the text
};

struct StartupLongHold {
    std::size_t held = 0;
    std::int64_t waited_ms = 0;
    std::optional<std::string> dialog;
};

struct StartupInjectGateOptions {
    std::function<void(const std::string& text, const InjectSource& source)> deliver;  // may throw
    std::function<bool()> is_booted;  // polled
    int settle_ms = 0;
    std::optional<int> poll_ms;      // default 250
    std::optional<int> long_hold_ms;  // <= 0 / unset: disabled
    std::string provider_name;
    std::function<void(const StartupLongHold&)> on_long_hold;
    std::function<void()> on_open;           // the TUI takes input; called before the held injects go out
    std::function<void()> on_dialog_stands;  // a startup dialog has waited for a person for long_hold_ms
    std::function<void(const StartupInjectDrop&)> on_drop;
    std::function<void(const std::string&)> log;
    std::function<std::int64_t()> now;
};

struct StartupInjectGate {
    std::function<void(const std::string& text, const InjectSource& source)> submit;
    std::function<void(const std::string& data)> note_output;
    std::function<bool()> is_open;
    std::function<void()> stop;
};

// Terminal output with OSC removed and CSI / control characters / whitespace runs folded to one space.
std::string plain_terminal_text(const std::string& output);
std::optional<std::string> detect_startup_dialog(const std::string& provider_name, const std::string& output,
                                                 const std::optional<std::string>& previous = std::nullopt);
// Contract C-20 (observe). "mcp-server-approval" | "workspace-trust" | previous | nullopt.
std::optional<std::string> resolve_startup_dialog(const std::string& plain, const std::optional<std::string>& previous);
bool session_start_observed_since(const std::string& state_path, std::int64_t since_ms);
// Hold a question answer that arrived before the TUI was ready; true when held.
bool hold_answer_until_ready(const StartupInjectGate& gate, const std::string& text, bool is_tui_question);
StartupInjectGate create_startup_inject_gate(StartupInjectGateOptions opts);

}  // namespace lictor
