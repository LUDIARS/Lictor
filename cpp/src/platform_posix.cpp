// Domain: native-runtime
#include "lictor/platform.hpp"

#include <cerrno>
#include <cstdlib>

#include <poll.h>
#include <pwd.h>
#include <unistd.h>

#include "platform_detail.hpp"

namespace lictor::platform {

namespace fs = std::filesystem;

bool is_windows() { return false; }

void unsetenv_utf8(const std::string& key) { ::unsetenv(key.c_str()); }

std::optional<std::string> getenv_utf8(const std::string& key) {
    const char* v = std::getenv(key.c_str());
    return v ? std::optional<std::string>(v) : std::nullopt;
}

std::vector<std::string> args_utf8(int argc, char** argv) { return std::vector<std::string>(argv + 1, argv + argc); }

std::string home_dir() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;  // os.homedir()
    if (const passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_dir) return pw->pw_dir;
    return "";
}

fs::path to_fs_path(std::string_view utf8) { return fs::path(std::string(utf8)); }
std::string from_fs_path(const fs::path& p) { return p.string(); }

void set_binary_stdio() {}

long detail::read_stdin_chunk(char* buf, std::size_t size) {
    for (;;) {
        const ssize_t n = ::read(STDIN_FILENO, buf, size);
        if (n < 0 && errno == EINTR) continue;
        return static_cast<long>(n);
    }
}

bool write_fd(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;  // terminal gone: ignore like the TS try/catch
        }
        bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

std::string read_stdin_for(std::chrono::milliseconds timeout) {
    std::string raw;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    char buf[8192];
    for (;;) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) break;
        pollfd p{STDIN_FILENO, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(left)) <= 0) break;
        const long n = detail::read_stdin_chunk(buf, sizeof buf);
        if (n <= 0) break;
        raw.append(buf, static_cast<std::size_t>(n));
    }
    return raw;
}

}  // namespace lictor::platform
