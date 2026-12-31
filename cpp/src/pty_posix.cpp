// Domain: native-runtime
// node-pty's UnixTerminal (forkpty) and the POSIX process.stdin/stdout tty
// bits wrap.ts uses. See lictor/pty.hpp.
#include "lictor/pty.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <span>
#include <poll.h>
#include <pthread.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "pty_detail.hpp"

extern char** environ;

namespace lictor::pty {

namespace {

using Clock = std::chrono::steady_clock;
// node-pty: DESTROY_SOCKET_TIMEOUT_MS. After the child exits, wait this long
// for the master side to report EOF before giving up on more output.
constexpr auto kDestroySocketTimeout = std::chrono::milliseconds(200);

// The termios node-pty hands to forkpty (pty.cc PtyFork).
void node_pty_termios(termios& t) {
    std::memset(&t, 0, sizeof t);
    t.c_iflag = ICRNL | IXON | IXANY | IMAXBEL | BRKINT;
#if defined(IUTF8)
    t.c_iflag |= IUTF8;
#endif
    t.c_oflag = OPOST | ONLCR;
    t.c_cflag = CREAD | CS8 | HUPCL;
    t.c_lflag = ICANON | ISIG | IEXTEN | ECHO | ECHOE | ECHOK | ECHOKE | ECHOCTL;
    t.c_cc[VEOF] = 4;
    t.c_cc[VEOL] = static_cast<cc_t>(-1);
    t.c_cc[VEOL2] = static_cast<cc_t>(-1);
    t.c_cc[VERASE] = 0x7f;
    t.c_cc[VWERASE] = 23;
    t.c_cc[VKILL] = 21;
    t.c_cc[VREPRINT] = 18;
    t.c_cc[VINTR] = 3;
    t.c_cc[VQUIT] = 0x1c;
    t.c_cc[VSUSP] = 26;
    t.c_cc[VSTART] = 17;
    t.c_cc[VSTOP] = 19;
    t.c_cc[VLNEXT] = 22;
    t.c_cc[VDISCARD] = 15;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
#if defined(__APPLE__)
    t.c_cc[VDSUSP] = 25;
    t.c_cc[VSTATUS] = 20;
#endif
    ::cfsetispeed(&t, B38400);
    ::cfsetospeed(&t, B38400);
}

std::optional<int> signal_number(const std::string& name) {
    static const std::pair<const char*, int> kSignals[] = {
        {"SIGHUP", SIGHUP},   {"SIGINT", SIGINT},   {"SIGQUIT", SIGQUIT}, {"SIGILL", SIGILL},
        {"SIGTRAP", SIGTRAP}, {"SIGABRT", SIGABRT}, {"SIGIOT", SIGIOT},   {"SIGBUS", SIGBUS},
        {"SIGFPE", SIGFPE},   {"SIGKILL", SIGKILL}, {"SIGUSR1", SIGUSR1}, {"SIGSEGV", SIGSEGV},
        {"SIGUSR2", SIGUSR2}, {"SIGPIPE", SIGPIPE}, {"SIGALRM", SIGALRM}, {"SIGTERM", SIGTERM},
        {"SIGCHLD", SIGCHLD}, {"SIGCONT", SIGCONT}, {"SIGSTOP", SIGSTOP}, {"SIGTSTP", SIGTSTP},
        {"SIGTTIN", SIGTTIN}, {"SIGTTOU", SIGTTOU}, {"SIGURG", SIGURG},   {"SIGXCPU", SIGXCPU},
        {"SIGXFSZ", SIGXFSZ}, {"SIGVTALRM", SIGVTALRM}, {"SIGPROF", SIGPROF}, {"SIGWINCH", SIGWINCH},
        {"SIGIO", SIGIO},     {"SIGSYS", SIGSYS},
    };
    for (const auto& [n, v] : kSignals)
        if (name == n) return v;
    return std::nullopt;
}

}  // namespace

struct Pty::Impl {
    pid_t pid = -1;
    int master = -1;

    std::mutex mu;  // guards master (close vs write/resize) and the write queue
    std::condition_variable cv;
    std::deque<std::string> queue;
    bool closed = false;
    bool started = false;

    std::atomic<bool> exited{false};
    std::atomic<Clock::rep> exited_at{0};
    int exit_code = 0;
    std::optional<int> exit_signal;
};

Pty::Pty(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Pty::~Pty() {
    std::lock_guard lock(impl_->mu);
    if (!impl_->started && impl_->master >= 0) {
        ::close(impl_->master);
        impl_->master = -1;
        impl_->closed = true;
    }
}

int Pty::pid() const { return static_cast<int>(impl_->pid); }

void Pty::write(std::string_view data) {
    std::lock_guard lock(impl_->mu);
    if (impl_->closed) return;
    impl_->queue.emplace_back(data);
    impl_->cv.notify_all();
}

void Pty::resize(int cols, int rows) {
    if (cols <= 0 || rows <= 0) throw std::invalid_argument("resizing must be done using positive cols and rows");
    std::lock_guard lock(impl_->mu);
    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(cols);
    ws.ws_row = static_cast<unsigned short>(rows);
    if (impl_->master < 0 || ::ioctl(impl_->master, TIOCSWINSZ, &ws) == -1) throw std::runtime_error("ioctl(2) failed.");
}

void Pty::kill(const std::optional<std::string>& signal) {
    // node-pty: try { process.kill(this.pid, signal || 'SIGHUP') } catch {}
    const auto sig = signal_number(signal.value_or("SIGHUP"));
    if (!sig) return;
    ::kill(impl_->pid, *sig);
}

void Pty::start() {
    auto self = shared_from_this();
    Impl* impl = impl_.get();
    {
        std::lock_guard lock(impl->mu);
        if (impl->started) return;
        impl->started = true;
    }

    // waitpid for this child only.
    std::thread([self, impl] {
        int status = 0;
        pid_t r;
        do {
            r = ::waitpid(impl->pid, &status, 0);
        } while (r < 0 && errno == EINTR);
        if (r == impl->pid) {
            if (WIFEXITED(status)) impl->exit_code = WEXITSTATUS(status);
            if (WIFSIGNALED(status)) impl->exit_signal = WTERMSIG(status);
        }
        impl->exited_at = Clock::now().time_since_epoch().count();
        impl->exited = true;
    }).detach();

    // Writer: socket.write semantics (queued, in order, never blocks JS).
    std::thread([self, impl] {
        for (;;) {
            std::string chunk;
            {
                std::unique_lock lock(impl->mu);
                impl->cv.wait(lock, [&] { return impl->closed || !impl->queue.empty(); });
                if (impl->closed) return;
                chunk = std::move(impl->queue.front());
                impl->queue.pop_front();
            }
            std::string_view rest(chunk);
            while (!rest.empty()) {
                std::unique_lock lock(impl->mu);
                if (impl->closed) return;
                const ssize_t n = ::write(impl->master, rest.data(), rest.size());
                if (n > 0) {
                    rest.remove_prefix(static_cast<std::size_t>(n));
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    const int fd = impl->master;
                    lock.unlock();
                    pollfd p{fd, POLLOUT, 0};
                    ::poll(&p, 1, 50);
                    continue;
                }
                break;  // the pty is gone; drop the rest
            }
        }
    }).detach();

    // Reader: data events in order, then exit once.
    std::thread([self, impl] {
        Utf8Chunker decoder;
        auto deliver = [&](const std::string& text) {
            if (text.empty() || !self->on_data) return;
            rt::JsScope js;
            try {
                self->on_data(text);
            } catch (...) {
                rt::report_background_error("pty data handler");
            }
        };
        char buf[65536];
        for (;;) {
            if (impl->exited) {
                const auto at = Clock::time_point(Clock::duration(impl->exited_at.load()));
                if (Clock::now() - at >= kDestroySocketTimeout) break;
            }
            pollfd p{impl->master, POLLIN, 0};
            const int pr = ::poll(&p, 1, 50);
            if (pr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pr == 0) continue;
            const ssize_t n = ::read(impl->master, buf, sizeof buf);
            if (n > 0) {
                deliver(decoder.push(std::string_view(buf, static_cast<std::size_t>(n))));
                continue;
            }
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            break;  // EOF / EIO: the slave side is closed
        }
        deliver(decoder.end());
        {
            std::lock_guard lock(impl->mu);
            impl->closed = true;
            impl->queue.clear();
            ::close(impl->master);
            impl->master = -1;
            impl->cv.notify_all();
        }
        // node-pty emits exit after both the socket close and waitpid.
        while (!impl->exited) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (self->on_exit) {
            rt::JsScope js;
            try {
                self->on_exit(impl->exit_code, impl->exit_signal);
            } catch (...) {
                rt::report_background_error("pty exit handler");
            }
        }
    }).detach();
}

std::shared_ptr<Pty> spawn(const std::string& file, std::span<const std::string> args, const SpawnOptions& opts) {
    // UnixTerminal: env = {...opt.env}; env.PWD = cwd; env.TERM = name.
    proc::Env env = opts.env ? *opts.env : proc::current_env();
    const std::string cwd = opts.cwd ? *opts.cwd : platform::current_dir();
    env["PWD"] = cwd;
    env["TERM"] = opts.name;

    // Everything the child needs is built before fork (no allocation after).
    std::vector<std::string> env_strings;
    env_strings.reserve(env.size());
    for (const auto& [k, v] : env) env_strings.push_back(k + "=" + v);
    std::vector<char*> envp;
    for (auto& s : env_strings) envp.push_back(s.data());
    envp.push_back(nullptr);
    std::vector<std::string> argv_strings;
    argv_strings.push_back(file);
    argv_strings.insert(argv_strings.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : argv_strings) argv.push_back(s.data());
    argv.push_back(nullptr);

    termios term;
    node_pty_termios(term);
    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(opts.cols);
    ws.ws_row = static_cast<unsigned short>(opts.rows);

    // Block signals across fork so the child cannot run our handlers.
    // (sigfillset and sigemptyset are macros on macOS, so they take no "::".)
    sigset_t all, old;
    sigfillset(&all);
    ::pthread_sigmask(SIG_SETMASK, &all, &old);

    int master = -1;
    const pid_t pid = ::forkpty(&master, nullptr, &term, &ws);
    if (pid == 0) {
        for (int s = 1; s < NSIG; ++s) {
            if (s == SIGKILL || s == SIGSTOP) continue;
            ::signal(s, SIG_DFL);
        }
        sigset_t none;
        sigemptyset(&none);
        ::pthread_sigmask(SIG_SETMASK, &none, nullptr);
        if (::chdir(cwd.c_str()) == -1) {
            ::perror("chdir(2) failed.");
            ::_exit(1);
        }
        environ = envp.data();
        ::execvp(argv[0], argv.data());
        ::perror("execvp(3) failed.");
        ::_exit(1);
    }
    ::pthread_sigmask(SIG_SETMASK, &old, nullptr);
    if (pid < 0) throw std::runtime_error("forkpty(3) failed.");

    const int fl = ::fcntl(master, F_GETFL);
    if (fl != -1) ::fcntl(master, F_SETFL, fl | O_NONBLOCK);
    ::fcntl(master, F_SETFD, FD_CLOEXEC);

    auto impl = std::make_unique<Pty::Impl>();
    impl->pid = pid;
    impl->master = master;
    return std::make_shared<Pty>(std::move(impl));
}

}  // namespace lictor::pty

namespace lictor::console {

namespace {

struct TtyState {
    std::mutex mu;
    bool raw = false;
    bool have_orig = false;
    termios orig{};
};

TtyState& tty() {
    static TtyState* s = new TtyState();
    return *s;
}

int g_winch_pipe[2] = {-1, -1};

void on_winch(int) {
    const int saved = errno;
    const char c = 1;
    [[maybe_unused]] const ssize_t n = ::write(g_winch_pipe[1], &c, 1);
    errno = saved;
}

}  // namespace

bool stdin_is_tty() { return ::isatty(STDIN_FILENO) == 1; }

// libuv uv_tty_set_mode(UV_TTY_MODE_RAW / UV_TTY_MODE_NORMAL).
bool set_raw_mode(bool raw) {
    auto& s = tty();
    std::lock_guard lock(s.mu);
    if (!stdin_is_tty()) throw std::runtime_error("setRawMode: stdin is not a TTY");
    const bool prev = s.raw;
    if (!s.have_orig) {
        if (::tcgetattr(STDIN_FILENO, &s.orig) != 0) throw std::runtime_error(std::string("setRawMode: ") + std::strerror(errno));
        s.have_orig = true;
    }
    termios t = s.orig;
    if (raw) {
        t.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        t.c_oflag |= ONLCR;
        t.c_cflag |= CS8;
        t.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
    }
    int rc;
    do {
        rc = ::tcsetattr(STDIN_FILENO, TCSADRAIN, &t);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) throw std::runtime_error(std::string("setRawMode: ") + std::strerror(errno));
    s.raw = raw;
    return prev;
}

bool is_raw() {
    auto& s = tty();
    std::lock_guard lock(s.mu);
    return s.raw;
}

void enable_vt_output() {}

Size size() {
    winsize ws{};
    if (::isatty(STDOUT_FILENO) == 1 && ::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0)
        return Size{ws.ws_col, ws.ws_row};
    return Size{80, 24};
}

namespace detail {

void start_resize_watcher() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (::isatty(STDOUT_FILENO) != 1) return;  // process.stdout is not a tty.WriteStream
        if (::pipe(g_winch_pipe) != 0) return;
        for (int fd : g_winch_pipe) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        ::fcntl(g_winch_pipe[1], F_SETFL, ::fcntl(g_winch_pipe[1], F_GETFL) | O_NONBLOCK);
        struct sigaction sa{};
        sa.sa_handler = on_winch;
        sa.sa_flags = SA_RESTART;
        sigemptyset(&sa.sa_mask);
        ::sigaction(SIGWINCH, &sa, nullptr);
        std::thread([] {
            char buf[64];
            for (;;) {
                const ssize_t n = ::read(g_winch_pipe[0], buf, sizeof buf);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) return;
                emit_resize();
            }
        }).detach();
    });
}

void start_stdin_reader() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            char buf[65536];
            for (;;) {
                const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
                if (n > 0) {
                    deliver_stdin(std::string_view(buf, static_cast<std::size_t>(n)));
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    pollfd p{STDIN_FILENO, POLLIN, 0};
                    ::poll(&p, 1, -1);
                    continue;
                }
                break;
            }
            deliver_stdin_end();
        }).detach();
    });
}

}  // namespace detail

}  // namespace lictor::console
