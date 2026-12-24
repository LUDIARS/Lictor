// Domain: native-runtime
#include "lictor/process.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "process_detail.hpp"

extern char** environ;

namespace lictor::proc {

namespace fs = std::filesystem;

std::string detail::env_get(const Env& env, const std::string& key) {
    const auto it = env.find(key);
    return it == env.end() ? "" : it->second;
}

const char detail::kPathListSeparator = ':';

std::vector<std::string> detail::executable_extensions(const Env&) { return {""}; }

bool detail::is_executable(const fs::path& p) { return ::access(p.c_str(), X_OK) == 0; }

bool detail::has_directory_part(const std::string& name) { return name.find('/') != std::string::npos; }

namespace {

using detail::env_get;
using detail::is_file;

std::vector<std::string> env_strings(const Env& env) {
    std::vector<std::string> out;
    out.reserve(env.size());
    for (const auto& [k, v] : env) out.push_back(k + "=" + v);
    return out;
}

std::optional<std::string> resolve_for_spawn(const std::string& file, const Env& env) {
    if (file.find('/') != std::string::npos) return file;
    std::string path = env_get(env, "PATH");
    if (path.empty()) path = "/usr/local/bin:/usr/bin:/bin";
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto colon = path.find(':', start);
        std::string dir = path.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
        if (dir.empty()) dir = ".";
        const std::string cand = dir + "/" + file;
        if (::access(cand.c_str(), X_OK) == 0 && is_file(cand)) return cand;
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return std::nullopt;
}

struct Started {
    pid_t pid = -1;
    int in_w = -1, out_r = -1, err_r = -1;
};

// fork + exec. Everything the child needs is prepared before fork, so the
// child only calls async-signal-safe functions.
Started start_process(const std::string& file, std::span<const std::string> args, const std::optional<std::string>& cwd,
                      const std::optional<Env>& env_opt, bool pipe_in, bool pipe_out, bool pipe_err, bool detached,
                      bool shell) {
    const Env env = env_opt ? *env_opt : current_env();
    std::vector<std::string> argv_s;
    std::string exe;
    if (shell) {
        std::string joined = file;
        for (const auto& a : args) joined += " " + a;
        exe = "/bin/sh";
        argv_s = {"/bin/sh", "-c", joined};
    } else {
        const auto resolved = resolve_for_spawn(file, env);
        if (!resolved) throw std::runtime_error("spawn " + file + " ENOENT");
        exe = *resolved;
        argv_s.push_back(file);
        for (const auto& a : args) argv_s.push_back(a);
    }
    std::vector<char*> argv;
    for (auto& s : argv_s) argv.push_back(s.data());
    argv.push_back(nullptr);
    auto env_s = env_strings(env);
    std::vector<char*> envp;
    for (auto& s : env_s) envp.push_back(s.data());
    envp.push_back(nullptr);

    int in_p[2] = {-1, -1}, out_p[2] = {-1, -1}, err_p[2] = {-1, -1}, exec_err[2] = {-1, -1};
    auto mk = [](int p[2]) {
        if (::pipe(p) != 0) throw std::runtime_error("pipe failed");
        ::fcntl(p[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(p[1], F_SETFD, FD_CLOEXEC);
    };
    if (pipe_in && !detached) mk(in_p);
    if (pipe_out && !detached) mk(out_p);
    if (pipe_err && !detached) mk(err_p);
    mk(exec_err);
    const char* cwd_c = cwd ? cwd->c_str() : nullptr;

    const pid_t pid = ::fork();
    if (pid < 0) throw std::runtime_error("fork failed");
    if (pid == 0) {
        if (detached) ::setsid();
        const int devnull = ::open("/dev/null", O_RDWR);
        ::dup2(in_p[0] >= 0 ? in_p[0] : devnull, 0);
        ::dup2(out_p[1] >= 0 ? out_p[1] : devnull, 1);
        ::dup2(err_p[1] >= 0 ? err_p[1] : devnull, 2);
        if (cwd_c && ::chdir(cwd_c) != 0) {
            const int e = errno;
            (void)!::write(exec_err[1], &e, sizeof e);
            ::_exit(127);
        }
        ::signal(SIGPIPE, SIG_DFL);
        ::execve(exe.c_str(), argv.data(), envp.data());
        const int e = errno;
        (void)!::write(exec_err[1], &e, sizeof e);
        ::_exit(127);
    }
    for (int fd : {in_p[0], out_p[1], err_p[1], exec_err[1]})
        if (fd >= 0) ::close(fd);
    int child_errno = 0;
    ssize_t n;
    do {
        n = ::read(exec_err[0], &child_errno, sizeof child_errno);
    } while (n < 0 && errno == EINTR);
    ::close(exec_err[0]);
    if (n == static_cast<ssize_t>(sizeof child_errno)) {
        int st = 0;
        ::waitpid(pid, &st, 0);
        for (int fd : {in_p[1], out_p[0], err_p[0]})
            if (fd >= 0) ::close(fd);
        throw std::runtime_error("spawn " + file + (child_errno == ENOENT ? " ENOENT" : std::string(" ") + std::strerror(child_errno)));
    }
    return Started{pid, in_p[1], out_p[0], err_p[0]};
}

void decode_status(int st, std::optional<int>& code, std::optional<int>& sig) {
    if (WIFEXITED(st)) code = WEXITSTATUS(st);
    else if (WIFSIGNALED(st)) sig = WTERMSIG(st);
}

}  // namespace

Env current_env() {
    Env env;
    for (char** e = environ; e && *e; ++e) {
        const std::string entry(*e);
        const auto eq = entry.find('=');
        if (eq == std::string::npos) continue;
        env.emplace(entry.substr(0, eq), entry.substr(eq + 1));
    }
    return env;
}

RunResult run(const std::string& file, std::span<const std::string> args, const RunOptions& opts) {
    RunResult r;
    rt::Await a;
    Started s;
    try {
        s = start_process(file, args, opts.cwd, opts.env, opts.input.has_value(), true, true, false, opts.shell);
    } catch (const std::exception& e) {
        r.error = e.what();
        return r;
    }
    std::string input = opts.input.value_or("");
    std::size_t in_off = 0;
    if (s.in_w >= 0) ::fcntl(s.in_w, F_SETFL, O_NONBLOCK);
    if (s.in_w >= 0 && input.empty()) {
        ::close(s.in_w);
        s.in_w = -1;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(opts.timeout_ms);
    char buf[16384];
    while (s.out_r >= 0 || s.err_r >= 0) {
        pollfd fds[3];
        int nfds = 0;
        if (s.out_r >= 0) fds[nfds++] = {s.out_r, POLLIN, 0};
        if (s.err_r >= 0) fds[nfds++] = {s.err_r, POLLIN, 0};
        if (s.in_w >= 0) fds[nfds++] = {s.in_w, POLLOUT, 0};
        int wait = -1;
        if (opts.timeout_ms > 0) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                r.timed_out = true;
                ::kill(s.pid, SIGTERM);
                break;
            }
            wait = static_cast<int>(left);
        }
        const int pr = ::poll(fds, static_cast<nfds_t>(nfds), wait);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < nfds; ++i) {
            if (!fds[i].revents) continue;
            if (fds[i].fd == s.in_w) {
                const ssize_t w = ::write(s.in_w, input.data() + in_off, input.size() - in_off);
                if (w > 0) in_off += static_cast<std::size_t>(w);
                if (w < 0 && errno != EAGAIN) in_off = input.size();
                if (in_off >= input.size()) {
                    ::close(s.in_w);
                    s.in_w = -1;
                }
                continue;
            }
            const ssize_t n = ::read(fds[i].fd, buf, sizeof buf);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                ::close(fds[i].fd);
                if (fds[i].fd == s.out_r) s.out_r = -1;
                else s.err_r = -1;
                continue;
            }
            std::string& dst = fds[i].fd == s.out_r ? r.out : r.err;
            if (dst.size() + static_cast<std::size_t>(n) > opts.max_buffer) {
                r.overflow = true;
                continue;
            }
            dst.append(buf, static_cast<std::size_t>(n));
        }
    }
    for (int fd : {s.in_w, s.out_r, s.err_r})
        if (fd >= 0) ::close(fd);
    int st = 0;
    while (::waitpid(s.pid, &st, 0) < 0 && errno == EINTR) {
    }
    decode_status(st, r.status, r.signal);
    return r;
}

struct Child::Impl {
    Started s;
    std::mutex mu;
    std::atomic<bool> exited{false};
    std::thread out_t, err_t, wait_t;
};

Child::Child(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Child::~Child() {
    for (auto* t : {&impl_->out_t, &impl_->err_t, &impl_->wait_t})
        if (t->joinable()) t->detach();
}
int Child::pid() const { return impl_->s.pid; }
bool Child::exited() const { return impl_->exited; }

bool Child::write_stdin(std::string_view data) {
    std::lock_guard lock(impl_->mu);
    if (impl_->s.in_w < 0) return false;
    rt::Await a;
    while (!data.empty()) {
        const ssize_t n = ::write(impl_->s.in_w, data.data(), data.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

void Child::close_stdin() {
    std::lock_guard lock(impl_->mu);
    if (impl_->s.in_w >= 0) {
        ::close(impl_->s.in_w);
        impl_->s.in_w = -1;
    }
}

void Child::kill() {
    if (!impl_->exited) ::kill(impl_->s.pid, SIGTERM);
}

void Child::start() {
    auto* impl = impl_.get();
    auto pump = [](int fd, const std::function<void(std::string_view)>& cb) {
        if (fd < 0) return;
        char buf[16384];
        for (;;) {
            const ssize_t n = ::read(fd, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            if (cb) {
                rt::JsScope js;
                try {
                    cb(std::string_view(buf, static_cast<std::size_t>(n)));
                } catch (...) {
                    rt::report_background_error("child output handler");
                }
            }
        }
        ::close(fd);
    };
    impl->out_t = std::thread([impl, pump, this] { pump(impl->s.out_r, on_stdout); });
    impl->err_t = std::thread([impl, pump, this] { pump(impl->s.err_r, on_stderr); });
    impl->wait_t = std::thread([impl, this] {
        int st = 0;
        while (::waitpid(impl->s.pid, &st, 0) < 0 && errno == EINTR) {
        }
        impl->exited = true;
        impl->out_t.join();
        impl->err_t.join();
        std::optional<int> code, sig;
        decode_status(st, code, sig);
        if (on_exit) {
            rt::JsScope js;
            try {
                on_exit(code, sig);
            } catch (...) {
                rt::report_background_error("child exit handler");
            }
        }
    });
}

std::shared_ptr<Child> spawn(const std::string& file, std::span<const std::string> args, const SpawnOptions& opts) {
    auto impl = std::make_unique<Child::Impl>();
    impl->s = start_process(file, args, opts.cwd, opts.env, opts.pipe_stdin, opts.pipe_stdout, opts.pipe_stderr, false,
                            opts.shell);
    return std::make_shared<Child>(std::move(impl));
}

std::optional<int> spawn_detached(const std::string& file, std::span<const std::string> args, const SpawnOptions& opts) {
    try {
        const Started s = start_process(file, args, opts.cwd, opts.env, false, false, false, true, opts.shell);
        // Reap it in the background so it never becomes a zombie of ours.
        std::thread([pid = s.pid] {
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {
            }
        }).detach();
        return s.pid;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool pid_alive(int pid) {
    if (pid <= 0) return false;
    return ::kill(pid, 0) == 0 || errno == EPERM;
}

bool kill_pid(int pid, bool force) { return ::kill(pid, force ? SIGKILL : SIGTERM) == 0; }

int self_pid() { return static_cast<int>(::getpid()); }
int parent_pid() { return static_cast<int>(::getppid()); }

std::string self_exe() {
#if defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) == 0) {
        std::error_code ec;
        auto p = fs::canonical(buf, ec);
        return ec ? std::string(buf) : p.string();
    }
    return "";
#else
    std::error_code ec;
    const auto p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : p.string();
#endif
}

std::string signal_name(int sig) {
    static const std::map<int, const char*> names = {
        {SIGHUP, "SIGHUP"},       {SIGQUIT, "SIGQUIT"}, {SIGTRAP, "SIGTRAP"}, {SIGBUS, "SIGBUS"},   {SIGKILL, "SIGKILL"},
        {SIGUSR1, "SIGUSR1"},     {SIGUSR2, "SIGUSR2"}, {SIGPIPE, "SIGPIPE"}, {SIGALRM, "SIGALRM"}, {SIGCHLD, "SIGCHLD"},
        {SIGCONT, "SIGCONT"},     {SIGSTOP, "SIGSTOP"}, {SIGTSTP, "SIGTSTP"}, {SIGTTIN, "SIGTTIN"}, {SIGTTOU, "SIGTTOU"},
        {SIGXCPU, "SIGXCPU"},     {SIGXFSZ, "SIGXFSZ"}, {SIGPROF, "SIGPROF"}, {SIGSYS, "SIGSYS"},
        {SIGVTALRM, "SIGVTALRM"},
    };
    const auto it = names.find(sig);
    return it != names.end() ? it->second : detail::standard_signal_name(sig);
}

}  // namespace lictor::proc
