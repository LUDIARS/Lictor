// Domain: permission-governance
#pragma once
// Short-lived Claude Code hooks (`lictor cli <name>-hook`), ported from
//   src/permission-hook.ts    PreToolUse  -> /v1/internal/permission-check
//   src/ask-question-hook.ts  PreToolUse  -> /v1/internal/ask-question (may deny)
//   src/notification-hook.ts  Notification -> /v1/internal/notification
//   src/send-file-hook.ts     PostToolUse -> /v1/internal/send-file
// Every hook is split into a pure "plan" (stdin + LICTOR_PORT -> request) and
// the I/O in run_hook, so tests can check the plan without a sidecar.
//
// Contract (all four): exit 0, and never block the tool. The TS versions of
// ask-question / notification exit 1 on `null` stdin or an out-of-range port
// (an unhandled rejection reaches cli.ts); the port keeps the documented
// contract instead. See spec/plan/2026-12-13-cpp-migration.md §5.
#include <optional>
#include <string>
#include <string_view>

#include "portus/json.hpp"

namespace lictor {

// `Number(process.env.LICTOR_PORT)` with JS semantics; nullopt is NaN.
// An unset or empty variable is NaN (the TS code tests truthiness first).
std::optional<double> js_number_from_env(const char* value);

struct HookPost {
    std::string path;
    portus::Json body;
    int timeout_ms = 3000;
    int port = 0;
};

std::optional<HookPost> plan_permission_hook(std::string_view stdin_bytes, std::optional<double> port);
std::optional<HookPost> plan_notification_hook(std::string_view stdin_bytes, std::optional<double> port);
std::optional<HookPost> plan_ask_question_hook(std::string_view stdin_bytes, std::optional<double> port);
std::optional<HookPost> plan_send_file_hook(std::string_view stdin_bytes, std::optional<double> port);

// src/send-file-relay.ts extractSendFileRelay.
std::optional<portus::Json> extract_send_file_relay(const portus::Json& input);

// src/ask-question-hook.ts readDisabledFlag / buildAskQuestionDenyDecision.
bool read_disabled_flag(std::string_view response_body);
std::string ask_question_deny_decision();

inline constexpr std::size_t kSendFileMaxStdin = 64 * 1024;

// Runs one hook end to end: reads all of stdin, posts, writes stdout.
// Returns the process exit code (always 0). `name` is e.g. "permission-hook";
// returns nullopt when `name` is not a hook handled here.
std::optional<int> run_hook(std::string_view name);

}  // namespace lictor
