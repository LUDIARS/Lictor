// Domain: structor-worktree
#pragma once
// src/structor/structor-runner.ts
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/platform.hpp"
#include "lictor/process.hpp"

namespace lictor::structor {

struct StructorOutcome {
    std::string status;  // done | refused | usage | error | unavailable
    std::optional<int> exit_code;
    std::optional<std::string> operation;
    std::optional<Json> result;
    std::optional<std::pair<std::string, std::string>> error;  // code, message
    Json to_json() const;
};
struct ExecOutput {
    std::optional<int> code;
    std::string out;
    std::string err;
    std::optional<std::string> spawn_error;
};
using ExecFn = std::function<ExecOutput(const std::string&, std::span<const std::string>, int)>;
inline constexpr int kStructorTimeoutMs = 180'000;

std::optional<std::string> resolve_structor_path(const proc::Env& env, bool windows = platform::is_windows());
ExecOutput exec_structor(const std::string& file, std::span<const std::string> args, int timeout_ms);
StructorOutcome classify_structor_output(const ExecOutput& output);
StructorOutcome run_structor(std::span<const std::string> args, const proc::Env& env, const ExecFn& exec = {},
                             int timeout_ms = kStructorTimeoutMs);
int http_status_for(const StructorOutcome& outcome);

}  // namespace lictor::structor
