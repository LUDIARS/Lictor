#pragma once
// Loopback HTTP sidecar (subset of src/sidecar.ts) on top of Portus.
#include <memory>
#include <optional>
#include <string>

#include "lictor/terminal.hpp"
#include "portus/event_loop.hpp"

namespace lictor {

inline constexpr std::size_t kMaxBodyBytes = 64 * 1024;

struct SidecarContext {
    Terminal* terminal = nullptr;
    PtyWriter pty_writer;  // empty: not wrapping a session (503 paths)
    std::string version = "0.0.0-cpp";
};

class Sidecar {
public:
    Sidecar(portus::EventLoop& loop, SidecarContext ctx);
    ~Sidecar();
    int listen();  // 127.0.0.1:0, returns the bound port
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Same rule as sidecar.ts: only 127.0.0.1 / ::1 / ::ffff:127.0.0.1.
bool is_loopback_peer(const std::string& remote_addr);

}  // namespace lictor
