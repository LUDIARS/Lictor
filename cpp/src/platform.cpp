// Domain: native-runtime
#include "lictor/platform.hpp"

#include <cstdio>

#include "platform_detail.hpp"

namespace lictor::platform {

namespace fs = std::filesystem;

std::string current_dir() {
    std::error_code ec;
    const auto p = fs::current_path(ec);
    return ec ? std::string(".") : from_fs_path(p);
}

std::string read_stdin_all(std::size_t cap, bool& too_large) {
    std::string out;
    char buf[8192];
    too_large = false;
    for (;;) {
        const long n = detail::read_stdin_chunk(buf, sizeof buf);
        if (n <= 0) break;
        if (out.size() + static_cast<std::size_t>(n) > cap) {
            too_large = true;  // keep draining so the writer never sees EPIPE
            continue;
        }
        out.append(buf, static_cast<std::size_t>(n));
    }
    return out;
}

void write_stdout(std::string_view bytes) {
    std::fwrite(bytes.data(), 1, bytes.size(), stdout);
    std::fflush(stdout);
}

}  // namespace lictor::platform
