// Domain: session-coordination
#pragma once
// The part shared by the short-lived Claude Code hooks (`lictor cli <name>-hook`):
// read stdin, let a pure "plan" turn it into one sidecar request, post it.
// Splitting the plan from the I/O lets tests check it without a sidecar.
//
// Contract (all hooks): exit 0, and never block the tool. The TS versions of
// ask-question / notification exit 1 on `null` stdin or an out-of-range port
// (an unhandled rejection reaches cli.ts); the port keeps the documented
// contract instead. See spec/plan/2026-12-13-cpp-migration.md §5.
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "lictor/jsutil.hpp"

namespace lictor {

struct HookPost {
    std::string path;
    Json body;
    int timeout_ms = 3000;
    int port = 0;
};

// port: Number(process.env.LICTOR_PORT); nullopt is NaN (also when unset or empty).
using HookPlanner = std::optional<HookPost> (*)(std::string_view stdin_bytes, std::optional<double> port);

// Number.isInteger(port) && 0 < port <= 65535.
std::optional<int> valid_hook_port(std::optional<double> port);
// JSON.stringify drops keys whose value is undefined; copy only keys present.
void copy_if_present(Json& out, const Json& in, std::string_view from, const std::string& to = "");

// The TS read stdin unbounded; keep a sane ceiling.
inline constexpr std::size_t kHookMaxStdin = std::size_t{256} * 1024 * 1024;

// Runs one hook end to end. on_response sees the sidecar's reply body.
// Returns the process exit code (always 0).
int run_hook_post(HookPlanner plan, std::size_t max_stdin = kHookMaxStdin,
                  const std::function<void(const std::string& body)>& on_response = {});

}  // namespace lictor
