// Domain: registry-link
#pragma once
// The way between a Lictor and the link on the same PC: a Unix socket or a named pipe that crosses
// accounts. Either end can tell, from the operating system, which account is at the other.
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace lictor::link {

using Clock = std::chrono::steady_clock;

// Used by one thread at a time.
class Stream {
public:
    Stream() = default;
    virtual ~Stream() = default;
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    // The whole of `size` bytes, or false: closed, failed or too late.
    virtual bool read(char* data, std::size_t size, Clock::time_point until) = 0;
    virtual bool write(std::string_view bytes, Clock::time_point until) = 0;
    // The account at the other end; empty when it cannot be told. A listener's stream knows it only
    // after a first read (Windows).
    virtual std::string account() = 0;
};

class Listener {
public:
    Listener() = default;
    virtual ~Listener() = default;
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    // Waits for the next connection; null once stopped.
    virtual std::unique_ptr<Stream> accept() = 0;
    // From any thread.
    virtual void stop() = 0;
};

// POSIX: the absolute path of a socket. Windows: a pipe name without "\\.\pipe\".
std::string default_pipe_name();
// Throws LinkError. Only one listener has a name at a time: a second one is told so. `client` is the
// account that may connect; the caller still checks Stream::account.
std::unique_ptr<Listener> listen_on(const std::string& name, const std::string& client);
// Null when nobody listens there in time.
std::unique_ptr<Stream> connect_to(const std::string& name, Clock::time_point until);

}  // namespace lictor::link
