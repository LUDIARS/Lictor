// Domain: native-runtime
#include "lictor/terminal.hpp"

#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

Terminal::Terminal(int fd) : sink_([fd](std::string_view bytes) { platform::write_fd(fd, bytes); }) {}

void Terminal::write(std::string_view bytes) {
    std::lock_guard lock(mu_);
    sink_(bytes);
}

void Terminal::set_title(std::string_view text) {
    const std::string safe = sanitize_title(text);
    if (safe.empty()) return;
    write("\x1b]0;" + safe + "\x07");
}

void Terminal::reset_title() { write("\x1b]0;\x07"); }

}  // namespace lictor
