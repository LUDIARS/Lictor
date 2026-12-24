// Domain: transcript-observation
#pragma once
// src/process-tree.ts
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

struct WindowsTreeKillOptions {
    std::optional<int> timeout_ms;  // default 30000
    // Injectable process runner (tests). Default proc::run.
    std::function<proc::RunResult(const std::string&, const std::vector<std::string>&, const proc::RunOptions&)> run_process;
};

struct ProcessTreeTerminationOptions {
    std::optional<std::string> platform;  // default process.platform
    std::function<void(long long pid)> kill_windows_tree;  // default kill_windows_process_tree; throws on failure
    std::function<void()> terminate_direct;  // required
};

// `taskkill /F /T /PID <pid>`; blocks (an `await`), throws std::runtime_error on failure.
void kill_windows_process_tree(long long pid, const WindowsTreeKillOptions& options = {});
// Non-Windows: terminate_direct(). Windows: taskkill tree, falling back to terminate_direct and rethrowing.
// Throws std::invalid_argument for a pid <= 0.
void terminate_process_tree(long long pid, const ProcessTreeTerminationOptions& options);

}  // namespace lictor
