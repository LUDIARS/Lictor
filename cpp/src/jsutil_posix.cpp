// Domain: native-runtime
#include "lictor/jsutil.hpp"

#include <cerrno>
#include <cstdio>
#include <stdexcept>

#include <fcntl.h>
#include <unistd.h>

#include "jsutil_detail.hpp"
#include "lictor/platform.hpp"

namespace lictor::fsx {

std::string tmp_dir() {
    for (const char* k : {"TMPDIR", "TMP", "TEMP"})
        if (auto v = platform::getenv_utf8(k); v && !v->empty()) {
            std::string p = *v;
            while (p.size() > 1 && p.back() == '/') p.pop_back();
            return p;
        }
    return "/tmp";
}

std::string hostname() {
    char buf[256] = {};
    if (::gethostname(buf, sizeof buf - 1) == 0) return buf;
    return "localhost";
}

void detail::write_new_file_synced(const std::string& path, std::string_view data) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) throw std::runtime_error("cannot create " + path);
    bool ok = platform::write_fd(fd, data);
    while (ok && ::fsync(fd) != 0) ok = errno == EINTR;
    ::close(fd);
    if (!ok) throw std::runtime_error("write failed: " + path);
}

void detail::replace_file(const std::string& from, const std::string& to) {
    if (std::rename(from.c_str(), to.c_str()) != 0) throw std::runtime_error("rename failed: " + to);
}

}  // namespace lictor::fsx
