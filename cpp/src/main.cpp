// lictor-cpp: feasibility prototype for the C++ port (see
// spec/plan/2026-12-13-cpp-migration.md). Two commands only:
//   lictor-cpp wrap <cmd> [args...]   run <cmd> in a pty with the sidecar
//   lictor-cpp cli <health|version|title|rename> [text]
//   lictor-cpp cli <permission|notification|ask-question|send-file|session-id>-hook
//   lictor-cpp cli attach-deliver <Event>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef _WIN32
#include <atomic>
#include <csignal>
#include <cstring>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

#include "lictor/pty.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/terminal.hpp"
#include "portus/event_loop.hpp"
#endif

#include "lictor/file_hooks.hpp"
#include "lictor/hooks.hpp"
#include "lictor/platform.hpp"
#include "portus/json.hpp"
#include "portus/net.hpp"

namespace {

#ifndef _WIN32

std::atomic<bool> g_resized{false};
void on_winch(int) { g_resized = true; }

void terminal_size(unsigned short& cols, unsigned short& rows) {
    winsize ws{};
    cols = 80;
    rows = 24;
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        cols = ws.ws_col;
        rows = ws.ws_row;
    }
}

int run_wrap(const std::vector<std::string>& argv) {
    lictor::Terminal terminal(STDOUT_FILENO);
    std::mutex pty_mu;
    int master = -1;
    lictor::PtyWriter pty_writer = [&](std::string_view bytes) {
        std::lock_guard lock(pty_mu);
        if (master >= 0) lictor::platform::write_fd(master, bytes);
    };

    portus::LoopThread loop_thread;
    lictor::Sidecar sidecar(loop_thread.loop(), lictor::SidecarContext{&terminal, pty_writer});
    int port = 0;
    loop_thread.loop().dispatch_sync([&] { port = sidecar.listen(); });

    unsigned short cols, rows;
    terminal_size(cols, rows);
    const std::vector<std::string> env = {"LICTOR_PORT=" + std::to_string(port)};
    const lictor::PtyChild child = lictor::spawn_in_pty(argv, env, cols, rows);
    {
        std::lock_guard lock(pty_mu);
        master = child.master_fd;
    }

    termios saved{};
    const bool raw = ::isatty(STDIN_FILENO) && ::tcgetattr(STDIN_FILENO, &saved) == 0;
    if (raw) {
        termios t = saved;
        ::cfmakeraw(&t);
        ::tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
    std::signal(SIGWINCH, on_winch);

    std::atomic<bool> done{false};
    std::thread stdin_pump([&] {
        char buf[4096];
        pollfd p{STDIN_FILENO, POLLIN, 0};
        while (!done) {
            if (::poll(&p, 1, 100) <= 0) continue;
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
            if (n <= 0) break;
            pty_writer(std::string_view(buf, static_cast<std::size_t>(n)));
        }
    });

    char buf[16384];
    for (;;) {
        if (g_resized.exchange(false)) {
            terminal_size(cols, rows);
            lictor::resize_pty(child.master_fd, cols, rows);
        }
        pollfd p{child.master_fd, POLLIN, 0};
        if (::poll(&p, 1, 100) < 0 && errno != EINTR) break;
        if (!(p.revents & (POLLIN | POLLHUP | POLLERR))) continue;
        const ssize_t n = ::read(child.master_fd, buf, sizeof buf);
        if (n <= 0) break;  // EIO once the child side closes
        terminal.write(std::string_view(buf, static_cast<std::size_t>(n)));
    }

    const int code = lictor::wait_child(child.pid);
    done = true;
    stdin_pump.join();
    loop_thread.loop().dispatch_sync([&] { sidecar.close(); });
    {
        std::lock_guard lock(pty_mu);
        ::close(master);
        master = -1;
    }
    if (raw) ::tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    return code;
}
#else
int run_wrap(const std::vector<std::string>&) {
    // The ConPTY host is Phase 2; on Windows only the hooks and cli run natively.
    std::fputs("lictor-cpp: wrap is not available on Windows yet (ConPTY host pending)\n", stderr);
    return 2;
}
#endif

int run_cli(const std::vector<std::string>& args) {
    // Hooks come first: they must not require LICTOR_PORT and always exit 0.
    if (!args.empty()) {
        if (const auto code = lictor::run_hook(args[0])) return *code;
        const std::vector<std::string> rest(args.begin() + 1, args.end());
        if (args[0] == "session-id-hook") return lictor::run_session_id_hook(rest);
        if (args[0] == "attach-deliver") return lictor::run_deliver_hook(rest);
    }
    const auto port_env = lictor::platform::getenv_utf8("LICTOR_PORT");
    const std::string port = port_env.value_or("");
    if (port.empty()) {
        std::fputs("lictor cli: LICTOR_PORT not set — this command must run under `lictor claude ...`\n", stderr);
        return 2;
    }
    if (args.empty()) {
        std::fputs("lictor cli: missing subcommand\n", stderr);
        return 2;
    }
    const std::string base = std::string("http://127.0.0.1:") + port;
    portus::FetchRequest req;
    req.timeout_ms = 5000;
    std::string path;
    const std::string& sub = args[0];
    auto join_text = [&] {
        std::string text;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) text += ' ';
            text += args[i];
        }
        return text;
    };
    if (sub == "health" || sub == "version") {
        path = "/v1/" + sub;
    } else if (sub == "title" || sub == "rename") {
        path = "/v1/" + sub;
        req.method = "POST";
        req.headers.push_back({"content-type", "application/json"});
        req.body = portus::Json::object({{"text", join_text()}}).dump();
    } else {
        std::fprintf(stderr, "lictor cli: unknown subcommand '%s'.\n", sub.c_str());
        return 2;
    }
    try {
        const auto res = portus::fetch(base + path, req);
        lictor::platform::write_stdout(res.body + "\n");
        return res.ok() ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lictor cli: sidecar unreachable: %s\n", e.what());
        return 1;
    }
}

}  // namespace

int main(int argc, char** argv) {
    lictor::platform::set_binary_stdio();
    std::vector<std::string> args = lictor::platform::args_utf8(argc, argv);
    if (args.empty()) {
        std::fputs("usage: lictor-cpp wrap <cmd> [args...] | lictor-cpp cli <sub> [text]\n", stderr);
        return 2;
    }
    const std::string cmd = args[0];
    args.erase(args.begin());
    if (cmd == "wrap" && !args.empty()) return run_wrap(args);
    if (cmd == "cli") return run_cli(args);
    std::fputs("usage: lictor-cpp wrap <cmd> [args...] | lictor-cpp cli <sub> [text]\n", stderr);
    return 2;
}
