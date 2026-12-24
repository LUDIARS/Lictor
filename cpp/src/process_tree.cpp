// Domain: transcript-observation
// src/process-tree.ts
#include "lictor/process_tree.hpp"

#include <exception>
#include <stdexcept>

namespace lictor {

namespace {

constexpr int kTaskkillTimeoutMs = 30'000;

// @implements SPEC-SESSION-PROCESS-TREE
void assert_process_id(long long pid) {
    if (pid <= 0) throw std::invalid_argument("invalid process id: " + std::to_string(pid));
}

const char* current_platform() {
#ifdef _WIN32
    return "win32";
#elif defined(__APPLE__)
    return "darwin";
#else
    return "linux";
#endif
}

}  // namespace

/**
 * Terminate one Windows process tree. Blocks only this task (the js lock is
 * released while taskkill runs).
 *
 * @implements SPEC-SESSION-PROCESS-TREE
 */
void kill_windows_process_tree(long long pid, const WindowsTreeKillOptions& options) {
    assert_process_id(pid);
    const int timeout_ms = options.timeout_ms.value_or(kTaskkillTimeoutMs);
    proc::RunOptions run_opts;
    run_opts.timeout_ms = timeout_ms;  // the child is killed on timeout
    const std::vector<std::string> args{"/F", "/T", "/PID", std::to_string(pid)};
    const proc::RunResult r = options.run_process ? options.run_process("taskkill", args, run_opts)
                                                  : proc::run("taskkill", args, run_opts);
    if (r.timed_out) {
        throw std::runtime_error("taskkill timed out after " + std::to_string(timeout_ms) + "ms for pid " +
                                 std::to_string(pid));
    }
    if (r.error) throw std::runtime_error(*r.error);
    if (r.status && *r.status == 0) return;
    throw std::runtime_error("taskkill exited with code " + (r.status ? std::to_string(*r.status) : std::string("null")) +
                             " for pid " + std::to_string(pid));
}

/**
 * Terminate the wrapped CLI and its descendants on Windows.
 *
 * node-pty's Windows kill can stop only the cmd/ConPTY launcher. taskkill /T
 * owns the normal tree cleanup; the direct kill is retained as an observable
 * degraded fallback so Concordia's reaper can handle any remaining orphan.
 *
 * @implements SPEC-SESSION-PROCESS-TREE
 */
void terminate_process_tree(long long pid, const ProcessTreeTerminationOptions& options) {
    assert_process_id(pid);
    if (options.platform.value_or(current_platform()) != "win32") {
        options.terminate_direct();
        return;
    }
    try {
        if (options.kill_windows_tree) options.kill_windows_tree(pid);
        else kill_windows_process_tree(pid);
    } catch (...) {
        const std::exception_ptr error = std::current_exception();
        try {
            options.terminate_direct();
        } catch (...) {
            // AggregateError([error, fallbackError], ...)
            throw std::runtime_error("process tree and direct termination both failed for pid " + std::to_string(pid));
        }
        std::rethrow_exception(error);
    }
}

}  // namespace lictor
