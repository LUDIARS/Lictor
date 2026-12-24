// Domain: native-runtime
#pragma once
// node-pty (the `pty.spawn` / IPty surface src/wrap.ts uses) and the bits of
// process.stdin / process.stdout that wrap.ts touches (isTTY, setRawMode,
// columns/rows, "resize", "data"/"end").
//
// POSIX: forkpty (cpp/src/pty_posix.cpp). Windows: ConPTY
// (cpp/src/pty_win.cpp). The command line on Windows is built with node-pty's
// argsToCommandLine rules (what wrap.ts gets today), and wrap.ts itself goes
// through "cmd.exe /d /s /c" to resolve claude.cmd.
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/process.hpp"

namespace lictor::pty {

struct SpawnOptions {
    std::string name = "xterm";        // node-pty: TERM (POSIX sets env.TERM = name)
    int cols = 80;
    int rows = 24;
    std::optional<std::string> cwd;    // nullopt: process.cwd()
    std::optional<proc::Env> env;      // nullopt: process.env
};

// IPty. Callbacks run under the js lock on the pty's reader thread, in order.
// on_data gets UTF-8 text split only on character boundaries (Node's
// StringDecoder; invalid bytes become U+FFFD). on_exit runs once, after the
// last on_data.
class Pty : public std::enable_shared_from_this<Pty> {
public:
    std::function<void(std::string_view)> on_data;
    // exit_code: WEXITSTATUS (0 when signalled) / GetExitCodeProcess.
    // signal: POSIX WTERMSIG when signalled, else nullopt (Windows: nullopt).
    std::function<void(int exit_code, std::optional<int> signal)> on_exit;

    ~Pty();
    int pid() const;
    // Queued and written in order on a writer thread; never blocks the caller.
    void write(std::string_view data);
    // Throws std::invalid_argument for non-positive sizes (node-pty).
    void resize(int cols, int rows);
    // POSIX: try { process.kill(pid, signal ?? "SIGHUP") } catch {} (an
    // unknown signal name is swallowed too, as in node-pty).
    // Windows: a signal throws ("Signals not supported on windows."); without
    // one the process is terminated and the pseudo console closed.
    void kill(const std::optional<std::string>& signal = std::nullopt);
    // Start delivering output. Set the callbacks first.
    void start();

    struct Impl;
    explicit Pty(std::unique_ptr<Impl> impl);

private:
    std::unique_ptr<Impl> impl_;
};

// pty.spawn(file, args, opts). Throws std::runtime_error when the pty cannot
// be created (Windows: also "File not found: <file>"). On POSIX an exec
// failure shows up as node-pty's: "execvp(3) failed.: ..." printed in the pty
// and exit code 1.
std::shared_ptr<Pty> spawn(const std::string& file, std::span<const std::string> args,
                           const SpawnOptions& opts = {});

// Streaming UTF-8 decoder with Node's StringDecoder chunking (exposed for the
// Windows/POSIX implementations; returns the decodable prefix, keeps the
// incomplete tail for the next call, end() flushes it lossily).
class Utf8Chunker {
public:
    std::string push(std::string_view bytes);
    std::string end();

private:
    std::string held_;
};

}  // namespace lictor::pty

namespace lictor::console {

struct Size {
    int cols;
    int rows;
};

// process.stdin.isTTY
bool stdin_is_tty();
// process.stdin.setRawMode(raw). Returns the previous isRaw. Throws when
// stdin is not a terminal or the mode cannot be set (Node throws too).
// Windows: raw also turns on VT processing for stdout (enable_vt_output).
bool set_raw_mode(bool raw);
// process.stdin.isRaw
bool is_raw();
// Windows: ENABLE_VIRTUAL_TERMINAL_PROCESSING + UTF-8 output code page on the
// stdout console (libuv does the VT translation itself). No-op on POSIX.
void enable_vt_output();
// { cols: process.stdout.columns ?? 80, rows: process.stdout.rows ?? 24 }
Size size();

// process.stdout.on("resize", cb) / off. SIGWINCH on POSIX, polling the
// console window size on Windows. cb runs under the js lock.
using ListenerId = unsigned long long;
ListenerId on_resize(std::function<void()> cb);
void off_resize(ListenerId id);

// process.stdin.on("data", cb) + on("end", end) + resume(). Raw byte chunks
// (Windows console input is read as UTF-16 and handed over as UTF-8), in
// order, under the js lock, from one reader thread. Calling it again replaces
// the callbacks. stop_stdin() = off("data") + pause(): later chunks are dropped.
void read_stdin(std::function<void(std::string_view)> on_chunk, std::function<void()> on_end = {});
void stop_stdin();

}  // namespace lictor::console
