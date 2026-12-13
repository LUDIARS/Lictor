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

class Terminal {
public:
    explicit Terminal(int fd = 1) : fd_(fd) {}
    void write(std::string_view bytes);
    // src/osc.ts setTitle / resetTitle. The payload is sanitized here, so
    // callers cannot pass raw bytes through to the terminal.
    void set_title(std::string_view text);
    void reset_title();

private:
    int fd_;
    std::mutex mu_;
};

using PtyWriter = std::function<void(std::string_view)>;

bool write_all(int fd, std::string_view bytes);

}  // namespace lictor
