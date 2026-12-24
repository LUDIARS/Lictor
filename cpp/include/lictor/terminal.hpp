// Domain: native-runtime
#pragma once
// The host terminal (Lictor's own stdout) and the pty master are written from
// several threads in C++ (pty pump, stdin pump, sidecar workers). Node wrote
// each chunk atomically on one thread; here every write goes through one
// mutex per sink so an OSC sequence or an injected command is never split by
// another writer.
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace lictor {

// Thread-safety: thread-safe
class Terminal {
public:
    using Sink = std::function<void(std::string_view)>;
    // Writes to a CRT file descriptor (1 = Lictor's stdout).
    explicit Terminal(int fd = 1);
    // Writes through `sink` (tests capture the bytes this way).
    explicit Terminal(Sink sink) : sink_(std::move(sink)) {}
    void write(std::string_view bytes);
    // src/osc.ts setTitle / resetTitle. The payload is sanitized here, so
    // callers cannot pass raw bytes through to the terminal.
    void set_title(std::string_view text);
    void reset_title();

private:
    Sink sink_;
    std::mutex mu_;
};

using PtyWriter = std::function<void(std::string_view)>;


}  // namespace lictor
