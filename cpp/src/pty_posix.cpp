#include "lictor/pty.hpp"

#include <cerrno>
#include <cstdlib>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

namespace lictor {

PtyChild spawn_in_pty(const std::vector<std::string>& argv, const std::vector<std::string>& extra_env,
                      unsigned short cols, unsigned short rows) {
    if (argv.empty()) throw std::invalid_argument("spawn_in_pty: empty argv");
    winsize ws{};
    ws.ws_col = cols;
    ws.ws_row = rows;
    int master = -1;
    const pid_t pid = ::forkpty(&master, nullptr, nullptr, &ws);
    if (pid < 0) throw std::runtime_error("forkpty failed");
    if (pid == 0) {
        for (const auto& kv : extra_env) ::putenv(const_cast<char*>(kv.c_str()));
        std::vector<char*> args;
        for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
        args.push_back(nullptr);
        ::execvp(args[0], args.data());
        ::_exit(127);
    }
    return PtyChild{pid, master};
}

void resize_pty(int master_fd, unsigned short cols, unsigned short rows) {
    winsize ws{};
    ws.ws_col = cols;
    ws.ws_row = rows;
    ::ioctl(master_fd, TIOCSWINSZ, &ws);
}

int wait_child(int pid) {
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

}  // namespace lictor
