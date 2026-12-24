// Domain: native-runtime
#pragma once
// Child processes (node:child_process replacement). Strings are UTF-8; on
// Windows the command line is built with the MSVCRT quoting rules, as libuv
// does, and no shell is involved unless the caller asks for one.
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lictor::proc {

using Env = std::map<std::string, std::string>;

// The current environment as a map (process.env copy).
Env current_env();

struct RunOptions {
    std::optional<std::string> cwd;
    std::optional<Env> env;          // nullopt: inherit
    int timeout_ms = 0;              // 0: none. On timeout the child is killed.
    std::size_t max_buffer = 64 * 1024 * 1024;  // per stream; excess is dropped and flagged
    std::optional<std::string> input;  // written to stdin, then closed (else stdin is null)
    bool shell = false;              // run `file` through /bin/sh -c or cmd.exe /d /s /c
};

struct RunResult {
    std::optional<int> status;  // exit code; nullopt when killed by a signal / failed to start
    std::optional<int> signal;  // POSIX signal number
    std::string out;
    std::string err;
    bool timed_out = false;
    bool overflow = false;
    std::optional<std::string> error;  // spawn failure (ENOENT ...), as spawnSync's result.error
};

// spawnSync / execFileSync / execFile. Blocks (releasing the js lock).
RunResult run(const std::string& file, std::span<const std::string> args, const RunOptions& opts = {});
// A braced list does not convert to std::span in C++23, hence the overloads.
inline RunResult run(const std::string& file, std::initializer_list<std::string> args, const RunOptions& opts = {}) {
    return run(file, std::span<const std::string>(args.begin(), args.size()), opts);
}

// execFileSync semantics: returns stdout; throws std::runtime_error when the
// process fails to start, exits non-zero, times out or is killed.
std::string run_checked(const std::string& file, std::span<const std::string> args, const RunOptions& opts = {});
inline std::string run_checked(const std::string& file, std::initializer_list<std::string> args,
                               const RunOptions& opts = {}) {
    return run_checked(file, std::span<const std::string>(args.begin(), args.size()), opts);
}

struct SpawnOptions {
    std::optional<std::string> cwd;
    std::optional<Env> env;
    bool pipe_stdin = true;
    bool pipe_stdout = true;
    bool pipe_stderr = true;
    bool detached = false;   // new session / process group; no pipes are kept
    bool shell = false;
};

// A running child with pipes (spawn()). Callbacks run under the js lock on a
// reader thread. on_exit runs once after both output streams reached EOF.
class Child {
public:
    std::function<void(std::string_view)> on_stdout;
    std::function<void(std::string_view)> on_stderr;
    std::function<void(std::optional<int> code, std::optional<int> signal)> on_exit;

    ~Child();
    int pid() const;
    bool write_stdin(std::string_view data);
    void close_stdin();
    // SIGTERM (POSIX) / TerminateProcess (Windows).
    void kill();
    bool exited() const;
    // Start the reader threads. Set the callbacks first.
    void start();

    struct Impl;
    explicit Child(std::unique_ptr<Impl> impl);

private:
    std::unique_ptr<Impl> impl_;
};

// Throws std::runtime_error when the process cannot be started.
std::shared_ptr<Child> spawn(const std::string& file, std::span<const std::string> args, const SpawnOptions& opts = {});

// Fire-and-forget detached process with stdio on /dev/null (child.unref()).
// Returns the pid, or nullopt when it could not start.
std::optional<int> spawn_detached(const std::string& file, std::span<const std::string> args,
                                  const SpawnOptions& opts = {});

// process.kill(pid, 0): true when the process exists.
bool pid_alive(int pid);
// process.kill(pid, "SIGTERM"); false when it failed.
bool kill_pid(int pid, bool force = false);
// process.pid / process.ppid
int self_pid();
int parent_pid();
// Absolute path of this executable (process.execPath).
std::string self_exe();
// The name of RunResult::signal / on_exit's signal ("SIGTERM"); the number when it has none.
std::string signal_name(int sig);

// Resolve a command on PATH the way a shell would (PATHEXT on Windows).
std::optional<std::string> which(const std::string& name, const Env* env = nullptr);

}  // namespace lictor::proc
