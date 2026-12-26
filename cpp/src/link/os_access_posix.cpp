// Domain: registry-link
#include "lictor/link/os_access.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <vector>

#include <fcntl.h>
#include <pwd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

namespace lictor::link {

namespace {

constexpr std::size_t kMaxFileBytes = std::size_t{64} * 1024;
constexpr std::size_t kMaxNameBuffer = std::size_t{1024} * 1024;

class File {
public:
    explicit File(const std::string& path) : fd_(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)) {}
    ~File() {
        if (fd_ >= 0) ::close(fd_);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int get() const { return fd_; }

private:
    int fd_;
};

}  // namespace

std::optional<std::string> account_of(const std::string& name) {
    uid_t uid = 0;
    const auto [end, ec] = std::from_chars(name.data(), name.data() + name.size(), uid);
    if (!name.empty() && ec == std::errc() && end == name.data() + name.size()) return std::to_string(uid);
    std::vector<char> buffer(std::size_t{4} * 1024);
    passwd entry{};
    passwd* found = nullptr;
    int result = 0;
    while ((result = ::getpwnam_r(name.c_str(), &entry, buffer.data(), buffer.size(), &found)) == ERANGE && buffer.size() < kMaxNameBuffer) buffer.resize(buffer.size() * 2);
    if (result != 0 || !found) return std::nullopt;
    return std::to_string(entry.pw_uid);
}

std::string own_account() { return std::to_string(::geteuid()); }

std::string read_guarded(const std::string& path, Guard guard, const std::string& what) {
    const File file(path);
    struct stat status{};
    if (file.get() < 0 || ::fstat(file.get(), &status) != 0 || !S_ISREG(status.st_mode)) throw LinkError(what + " cannot be read");
    // The owner can always change the mode, so it must be this account (or root).
    const mode_t others = guard == Guard::secret ? S_IRWXG | S_IRWXO : S_IWGRP | S_IWOTH;
    if ((status.st_uid != ::geteuid() && status.st_uid != 0) || (status.st_mode & others) != 0)
        throw LinkError(what + (guard == Guard::secret ? " can be read by another account" : " can be changed by another account"));
    std::string out;
    std::array<char, 4096> part{};
    for (;;) {
        const ssize_t got = ::read(file.get(), part.data(), part.size());
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) throw LinkError(what + " cannot be read");
        if (got == 0) break;
        out.append(part.data(), static_cast<std::size_t>(got));
        if (out.size() > kMaxFileBytes) throw LinkError(what + " is too large");
    }
    if (out.empty()) throw LinkError(what + " is empty");
    return out;
}

void seal_process() {
    const rlimit none{0, 0};
    bool sealed = ::setrlimit(RLIMIT_CORE, &none) == 0;
#ifdef __linux__
    sealed = ::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0 && sealed;
#endif
    if (!sealed) throw LinkError("the link cannot guard its own process");
}

}  // namespace lictor::link
