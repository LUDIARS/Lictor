#include "lictor/terminal.hpp"

#include <cerrno>
#include <unistd.h>

#include "lictor/text.hpp"

namespace lictor {

bool write_all(int fd, std::string_view bytes) {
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

void Terminal::write(std::string_view bytes) {
    std::lock_guard lock(mu_);
    write_all(fd_, bytes);
}

void Terminal::set_title(std::string_view text) {
    const std::string safe = sanitize_title(text);
    if (safe.empty()) return;
    write("\x1b]0;" + safe + "\x07");
}

void Terminal::reset_title() { write("\x1b]0;\x07"); }

}  // namespace lictor
