// Domain: native-runtime
#include "lictor/fs_stat.hpp"

#include <cerrno>
#include <stdexcept>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/sysmacros.h>
#endif

#include "lictor/js_json.hpp"

namespace lictor::fsx {

std::optional<LStat> lstat_file(const std::string& path) {
    LStat st;
#if defined(__linux__)
    struct statx sx{};
    if (statx(AT_FDCWD, path.c_str(), AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS | STATX_BTIME, &sx) != 0) {
        if (errno == ENOENT) return std::nullopt;
        throw std::runtime_error("lstat failed: " + path);
    }
    st.is_file = S_ISREG(sx.stx_mode);
    st.dev = std::to_string(static_cast<unsigned long long>(makedev(sx.stx_dev_major, sx.stx_dev_minor)));
    st.ino = std::to_string(static_cast<unsigned long long>(sx.stx_ino));
    st.birth_sec = sx.stx_btime.tv_sec;
    st.birth_nsec = sx.stx_btime.tv_nsec;
#else
    struct stat sb{};
    if (::lstat(path.c_str(), &sb) != 0) {
        if (errno == ENOENT) return std::nullopt;
        throw std::runtime_error("lstat failed: " + path);
    }
    st.is_file = S_ISREG(sb.st_mode);
    st.dev = std::to_string(static_cast<unsigned long long>(sb.st_dev));
    st.ino = std::to_string(static_cast<unsigned long long>(sb.st_ino));
#ifdef __APPLE__
    st.birth_sec = sb.st_birthtimespec.tv_sec;
    st.birth_nsec = sb.st_birthtimespec.tv_nsec;
#endif
#endif
    return st;
}

std::optional<FileStat> stat_path(const std::string& path) {
    struct stat sb{};
    if (::stat(path.c_str(), &sb) != 0) return std::nullopt;
    FileStat st;
    st.is_file = S_ISREG(sb.st_mode);
    st.is_dir = S_ISDIR(sb.st_mode);
    st.size = static_cast<double>(sb.st_size);
#if defined(__APPLE__)
    st.mtime_ms = static_cast<double>(sb.st_mtimespec.tv_sec) * 1000.0 + static_cast<double>(sb.st_mtimespec.tv_nsec) / 1e6;
    const double birth =
        static_cast<double>(sb.st_birthtimespec.tv_sec) * 1000.0 + static_cast<double>(sb.st_birthtimespec.tv_nsec) / 1e6;
#else
    st.mtime_ms = static_cast<double>(sb.st_mtim.tv_sec) * 1000.0 + static_cast<double>(sb.st_mtim.tv_nsec) / 1e6;
    double birth = 0;
#if defined(__linux__) && defined(STATX_BTIME)
    struct statx sx{};
    if (::statx(AT_FDCWD, path.c_str(), 0, STATX_BTIME, &sx) == 0 && (sx.stx_mask & STATX_BTIME))
        birth = static_cast<double>(sx.stx_btime.tv_sec) * 1000.0 + static_cast<double>(sx.stx_btime.tv_nsec) / 1e6;
#endif
#endif
    st.identity = std::to_string(static_cast<unsigned long long>(sb.st_dev)) + ":" +
                  std::to_string(static_cast<unsigned long long>(sb.st_ino)) + ":" + js_number_to_string(birth);
    return st;
}

bool create_exclusive(const std::string& path, const std::string& content) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) return false;
    if (!content.empty()) {
        const ssize_t n = ::write(fd, content.data(), content.size());  // owner 記録は best-effort
        (void)n;
    }
    ::close(fd);
    return true;
}

}  // namespace lictor::fsx
