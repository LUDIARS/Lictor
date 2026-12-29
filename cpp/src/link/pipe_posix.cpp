// Domain: registry-link
// Unix sockets. The kernel names the account at the other end (SO_PEERCRED / getpeereid).
#include "lictor/link/pipe.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "lictor/link/os_access.hpp"

namespace lictor::link {

namespace {

constexpr int kBacklog = 64;
constexpr int kRetryMs = 100;

class Fd {
public:
    Fd() = default;
    explicit Fd(int fd) : fd_(fd) {}
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        std::swap(fd_, other.fd_);
        return *this;
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() {
        if (fd_ >= 0) ::close(fd_);
    }
    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};

bool prepare(int fd) { return ::fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && ::fcntl(fd, F_SETFL, O_NONBLOCK) == 0; }

Fd new_socket() {
    Fd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
    if (fd && !prepare(fd.get())) return {};
    return fd;
}

std::optional<sockaddr_un> address_of(const std::string& path) {
    sockaddr_un out{};
    if (path.empty() || path.front() != '/' || path.size() >= sizeof(out.sun_path)) return std::nullopt;
    out.sun_family = AF_UNIX;
    std::memcpy(out.sun_path, path.c_str(), path.size() + 1);
    return out;
}

const sockaddr* generic(const sockaddr_un& address) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the socket API takes every address type as sockaddr (§C2.5)
    return reinterpret_cast<const sockaddr*>(&address);
}

// Waits until `fd` is ready for `events` (or broken); false when it is too late.
bool wait_for(int fd, short events, Clock::time_point until) {
    for (;;) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count();
        if (left <= 0) return false;
        pollfd one{fd, events, 0};
        const int ready = ::poll(&one, 1, static_cast<int>(std::min<std::int64_t>(left, std::numeric_limits<int>::max())));
        if (ready > 0) return true;
        if (ready < 0 && errno != EINTR) return false;
    }
}

bool try_again() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

class UnixStream final : public Stream {
public:
    explicit UnixStream(Fd fd) : fd_(std::move(fd)) {}

    bool read(char* data, std::size_t size, Clock::time_point until) override {
        while (size > 0) {
            const ssize_t got = ::recv(fd_.get(), data, size, 0);
            if (got > 0) {
                data += got;
                size -= static_cast<std::size_t>(got);
            } else if (got == 0 || !try_again() || !wait_for(fd_.get(), POLLIN, until)) {
                return false;
            }
        }
        return true;
    }

    bool write(std::string_view bytes, Clock::time_point until) override {
        while (!bytes.empty()) {
#ifdef MSG_NOSIGNAL
            const ssize_t sent = ::send(fd_.get(), bytes.data(), bytes.size(), MSG_NOSIGNAL);
#else
            const ssize_t sent = ::send(fd_.get(), bytes.data(), bytes.size(), 0);
#endif
            if (sent > 0) bytes.remove_prefix(static_cast<std::size_t>(sent));
            else if (!try_again() || !wait_for(fd_.get(), POLLOUT, until)) return false;
        }
        return true;
    }

    std::string account() override {
#ifdef __linux__
        ucred peer{};
        socklen_t size = sizeof(peer);
        if (::getsockopt(fd_.get(), SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || size != sizeof(peer)) return {};
        return std::to_string(peer.uid);
#else
        uid_t uid = 0;
        gid_t gid = 0;
        return ::getpeereid(fd_.get(), &uid, &gid) == 0 ? std::to_string(uid) : std::string();
#endif
    }

private:
    Fd fd_;
};

// The folder must be one that no other account can change: whoever can, can put its own socket there.
void check_folder(const std::string& path) {
    const std::string folder = path.substr(0, std::max<std::size_t>(path.rfind('/'), 1));
    struct stat status{};
    if (::lstat(folder.c_str(), &status) != 0 || !S_ISDIR(status.st_mode)) throw LinkError("the folder of the link's socket does not exist");
    if ((status.st_uid != ::geteuid() && status.st_uid != 0) || (status.st_mode & (S_IWGRP | S_IWOTH)) != 0)
        throw LinkError("the folder of the link's socket can be changed by another account");
}

class UnixListener final : public Listener {
public:
    explicit UnixListener(const std::string& path) {
        const auto address = address_of(path);
        if (!address) throw LinkError("the link's socket needs a short absolute path");
        check_folder(path);
        // The lock, not the socket file, says whether another link lives: a killed one leaves its file behind.
        lock_ = Fd(::open((path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR));
        if (!lock_) throw LinkError("the link's lock file cannot be opened");
        if (::flock(lock_.get(), LOCK_EX | LOCK_NB) != 0) throw LinkError("another link already serves this name");
        std::array<int, 2> ends{-1, -1};
        if (::pipe(ends.data()) != 0) throw LinkError("the link cannot listen");
        stop_read_ = Fd(ends[0]);
        stop_write_ = Fd(ends[1]);
        socket_ = new_socket();
        if (!socket_ || !prepare(ends[0]) || !prepare(ends[1])) throw LinkError("the link cannot listen");
        ::unlink(path.c_str());
        if (::bind(socket_.get(), generic(*address), sizeof(*address)) != 0) throw LinkError("the link cannot listen");
        path_ = path;
        // Anyone may connect; the account decides who is answered.
        if (::chmod(path.c_str(), S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH) != 0 || ::listen(socket_.get(), kBacklog) != 0) {
            ::unlink(path.c_str());
            throw LinkError("the link cannot listen");
        }
    }
    ~UnixListener() override { ::unlink(path_.c_str()); }

    std::unique_ptr<Stream> accept() override {
        for (;;) {
            std::array<pollfd, 2> both{pollfd{stop_read_.get(), POLLIN, 0}, pollfd{socket_.get(), POLLIN, 0}};
            if (::poll(both.data(), both.size(), -1) < 0 && errno != EINTR) return nullptr;
            if (both[0].revents != 0) return nullptr;
            if (both[1].revents == 0) continue;
            Fd fd(::accept(socket_.get(), nullptr, nullptr));
            if (fd && prepare(fd.get())) return std::make_unique<UnixStream>(std::move(fd));
            // Out of descriptors: the connection stays in the queue, so wait instead of spinning.
            if (!fd && !try_again() && errno != ECONNABORTED && ::poll(both.data(), 1, kRetryMs) > 0) return nullptr;
        }
    }

    void stop() override {
        const char byte = 0;
        // Stays readable: every later accept() returns at once too.
        [[maybe_unused]] const ssize_t written = ::write(stop_write_.get(), &byte, 1);
    }

private:
    Fd lock_;
    Fd stop_read_;
    Fd stop_write_;
    Fd socket_;
    std::string path_;
};

}  // namespace

std::string default_pipe_name() { return "/run/lictor-link/link.sock"; }

std::unique_ptr<Listener> listen_on(const std::string& name, const std::string& /*client*/) { return std::make_unique<UnixListener>(name); }

std::unique_ptr<Stream> connect_to(const std::string& name, Clock::time_point until) {
    const auto address = address_of(name);
    Fd fd = new_socket();
    if (!address || !fd) return nullptr;
    for (;;) {
        if (::connect(fd.get(), generic(*address), sizeof(*address)) == 0) return std::make_unique<UnixStream>(std::move(fd));
        // EAGAIN: the queue of the listener is full. A Unix socket never answers EINPROGRESS.
        if (errno != EAGAIN && errno != EINTR) return nullptr;
        if (Clock::now() >= until) return nullptr;
        ::poll(nullptr, 0, kRetryMs / 10);
    }
}

}  // namespace lictor::link
