// Domain: native-runtime
#include "lictor/process.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "lictor/platform.hpp"
#include "lictor/rt.hpp"

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
extern char** environ;
#else
extern char** environ;
#endif
#endif

namespace lictor::proc {

namespace fs = std::filesystem;

namespace {

std::string env_get(const Env& env, const std::string& key) {
#ifdef _WIN32
    // Windows env names are case-insensitive.
    for (const auto& [k, v] : env) {
        if (k.size() == key.size() && ::_stricmp(k.c_str(), key.c_str()) == 0) return v;
    }
    return "";
#else
    const auto it = env.find(key);
    return it == env.end() ? "" : it->second;
#endif
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

}  // namespace

#ifdef _WIN32
namespace {

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// libuv quote_cmd_arg (MSVCRT argument rules).
std::wstring quote_arg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    if (arg.find_first_of(L"\"\\") == std::wstring::npos) return L"\"" + arg + L"\"";
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out += L'"';
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out += c;
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out += L'"';
    return out;
}

std::wstring build_command_line(const std::string& file, const std::vector<std::string>& args, bool shell) {
    if (shell) {
        // Node: cmd.exe /d /s /c "<file args...>" with verbatim arguments.
        std::string joined = file;
        for (const auto& a : args) joined += " " + a;
        return L"cmd.exe /d /s /c \"" + widen(joined) + L"\"";
    }
    std::wstring line = quote_arg(widen(file));
    for (const auto& a : args) line += L" " + quote_arg(widen(a));
    return line;
}

std::wstring build_env_block(const Env& env) {
    std::wstring block;
    for (const auto& [k, v] : env) {
        block += widen(k) + L"=" + widen(v);
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

// libuv search_path: a name without an extension also tries .com and .exe.
std::optional<std::string> resolve_for_spawn(const std::string& file, const Env& env) {
    const fs::path p = platform::to_fs_path(file);
    auto try_exts = [&](const fs::path& base) -> std::optional<std::string> {
        if (base.has_extension() && is_file(base)) return platform::from_fs_path(base);
        for (const wchar_t* ext : {L".com", L".exe"}) {
            fs::path c = base;
            c += ext;
            if (is_file(c)) return platform::from_fs_path(c);
        }
        if (is_file(base)) return platform::from_fs_path(base);
        return std::nullopt;
    };
    if (p.has_parent_path()) return try_exts(p);
    std::error_code ec;
    if (auto r = try_exts(fs::current_path(ec) / p)) return r;
    const std::string path = env_get(env, "PATH");
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto semi = path.find(';', start);
        std::string dir = path.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
        if (!dir.empty()) {
            if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
            if (auto r = try_exts(platform::to_fs_path(dir) / p)) return r;
        }
        if (semi == std::string::npos) break;
        start = semi + 1;
    }
    return std::nullopt;
}

struct WinProcess {
    HANDLE process = nullptr;
    DWORD pid = 0;
    HANDLE in_w = nullptr;
    HANDLE out_r = nullptr;
    HANDLE err_r = nullptr;
};

WinProcess start_process(const std::string& file, const std::vector<std::string>& args, const std::optional<std::string>& cwd,
                         const std::optional<Env>& env_opt, bool pipe_in, bool pipe_out, bool pipe_err, bool detached,
                         bool shell) {
    const Env env = env_opt ? *env_opt : current_env();
    std::string exe = file;
    if (!shell) {
        const auto resolved = resolve_for_spawn(file, env);
        if (!resolved) throw std::runtime_error("spawn " + file + " ENOENT");
        exe = *resolved;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    WinProcess wp;
    HANDLE in_r = nullptr, out_w = nullptr, err_w = nullptr;
    auto make_pipe = [&](HANDLE& r, HANDLE& w, bool child_reads) {
        if (!::CreatePipe(&r, &w, &sa, 0)) throw std::runtime_error("CreatePipe failed");
        ::SetHandleInformation(child_reads ? w : r, HANDLE_FLAG_INHERIT, 0);
    };
    HANDLE nul_in = ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE nul_out = ::CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    if (pipe_in && !detached) make_pipe(in_r, wp.in_w, true);
    if (pipe_out && !detached) make_pipe(wp.out_r, out_w, false);
    if (pipe_err && !detached) make_pipe(wp.err_r, err_w, false);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_r ? in_r : nul_in;
    si.StartupInfo.hStdOutput = out_w ? out_w : nul_out;
    si.StartupInfo.hStdError = err_w ? err_w : nul_out;

    // Only the three stdio handles are inherited.
    HANDLE inherit[3] = {si.StartupInfo.hStdInput, si.StartupInfo.hStdOutput, si.StartupInfo.hStdError};
    DWORD n_inherit = si.StartupInfo.hStdOutput == si.StartupInfo.hStdError ? 2 : 3;
    SIZE_T attr_size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<unsigned char> attr_buf(attr_size);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    ::InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size);
    ::UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                                n_inherit * sizeof(HANDLE), nullptr, nullptr);

    std::wstring cmd = build_command_line(shell ? file : exe, args, shell);
    std::wstring env_block = build_env_block(env);
    std::wstring wcwd = cwd ? widen(*cwd) : std::wstring();
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW;
    if (detached) flags |= DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    PROCESS_INFORMATION pi{};
    std::wstring app = shell ? std::wstring() : widen(exe);
    const BOOL ok = ::CreateProcessW(shell ? nullptr : app.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags,
                                     env_block.data(), cwd ? wcwd.c_str() : nullptr, &si.StartupInfo, &pi);
    const DWORD err = ::GetLastError();
    ::DeleteProcThreadAttributeList(si.lpAttributeList);
    for (HANDLE h : {in_r, out_w, err_w, nul_in, nul_out})
        if (h && h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
    if (!ok) {
        for (HANDLE h : {wp.in_w, wp.out_r, wp.err_r})
            if (h) ::CloseHandle(h);
        throw std::runtime_error("spawn " + file + (err == ERROR_FILE_NOT_FOUND ? " ENOENT" : " failed (" + std::to_string(err) + ")"));
    }
    ::CloseHandle(pi.hThread);
    wp.process = pi.hProcess;
    wp.pid = pi.dwProcessId;
    return wp;
}

void read_all(HANDLE h, std::string& out, std::size_t max, bool& overflow) {
    char buf[8192];
    DWORD n = 0;
    while (::ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) {
        if (out.size() + n > max) {
            overflow = true;
            continue;
        }
        out.append(buf, n);
    }
}

}  // namespace

Env current_env() {
    Env env;
    wchar_t* block = ::GetEnvironmentStringsW();
    for (const wchar_t* p = block; p && *p; p += std::wcslen(p) + 1) {
        const std::wstring entry(p);
        const auto eq = entry.find(L'=', 1);  // "=C:=C:\..." entries start with '='
        if (eq == std::wstring::npos) continue;
        env[narrow(entry.substr(0, eq))] = narrow(entry.substr(eq + 1));
    }
    if (block) ::FreeEnvironmentStringsW(block);
    return env;
}

RunResult run(const std::string& file, const std::vector<std::string>& args, const RunOptions& opts) {
    RunResult r;
    rt::Await a;
    WinProcess wp;
    try {
        wp = start_process(file, args, opts.cwd, opts.env, opts.input.has_value(), true, true, false, opts.shell);
    } catch (const std::exception& e) {
        r.error = e.what();
        return r;
    }
    std::thread writer;
    if (wp.in_w) {
        writer = std::thread([h = wp.in_w, data = *opts.input] {
            DWORD n = 0;
            std::size_t off = 0;
            while (off < data.size() &&
                   ::WriteFile(h, data.data() + off, static_cast<DWORD>(std::min<std::size_t>(data.size() - off, 1 << 20)), &n, nullptr))
                off += n;
            ::CloseHandle(h);
        });
    }
    bool of1 = false, of2 = false;
    std::thread err_reader([&] { read_all(wp.err_r, r.err, opts.max_buffer, of2); });
    std::thread out_reader([&] { read_all(wp.out_r, r.out, opts.max_buffer, of1); });
    const DWORD wait = ::WaitForSingleObject(wp.process, opts.timeout_ms > 0 ? static_cast<DWORD>(opts.timeout_ms) : INFINITE);
    if (wait == WAIT_TIMEOUT) {
        r.timed_out = true;
        ::TerminateProcess(wp.process, 1);
        ::WaitForSingleObject(wp.process, INFINITE);
    }
    out_reader.join();
    err_reader.join();
    if (writer.joinable()) writer.join();
    DWORD code = 0;
    ::GetExitCodeProcess(wp.process, &code);
    ::CloseHandle(wp.process);
    ::CloseHandle(wp.out_r);
    ::CloseHandle(wp.err_r);
    r.overflow = of1 || of2;
    if (r.timed_out) r.signal = 15;
    else r.status = static_cast<int>(code);
    return r;
}

struct Child::Impl {
    WinProcess wp;
    std::mutex mu;
    std::atomic<bool> exited{false};
    std::thread out_t, err_t, wait_t;
};

Child::Child(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Child::~Child() {
    for (auto* t : {&impl_->out_t, &impl_->err_t, &impl_->wait_t})
        if (t->joinable()) t->detach();
}
int Child::pid() const { return static_cast<int>(impl_->wp.pid); }
bool Child::exited() const { return impl_->exited; }

bool Child::write_stdin(std::string_view data) {
    std::lock_guard lock(impl_->mu);
    if (!impl_->wp.in_w) return false;
    rt::Await a;
    std::size_t off = 0;
    while (off < data.size()) {
        DWORD n = 0;
        if (!::WriteFile(impl_->wp.in_w, data.data() + off, static_cast<DWORD>(data.size() - off), &n, nullptr)) return false;
        off += n;
    }
    return true;
}

void Child::close_stdin() {
    std::lock_guard lock(impl_->mu);
    if (impl_->wp.in_w) {
        ::CloseHandle(impl_->wp.in_w);
        impl_->wp.in_w = nullptr;
    }
}

void Child::kill() {
    if (!impl_->exited) ::TerminateProcess(impl_->wp.process, 1);
}

void Child::start() {
    auto* impl = impl_.get();
    auto pump = [](HANDLE h, const std::function<void(std::string_view)>& cb) {
        if (!h) return;
        char buf[16384];
        DWORD n = 0;
        while (::ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) {
            if (cb) {
                rt::JsScope js;
                try {
                    cb(std::string_view(buf, n));
                } catch (...) {
                    rt::report_background_error("child output handler");
                }
            }
        }
    };
    impl->out_t = std::thread([impl, pump, this] { pump(impl->wp.out_r, on_stdout); });
    impl->err_t = std::thread([impl, pump, this] { pump(impl->wp.err_r, on_stderr); });
    impl->wait_t = std::thread([impl, this] {
        ::WaitForSingleObject(impl->wp.process, INFINITE);
        impl->out_t.join();
        impl->err_t.join();
        DWORD code = 0;
        ::GetExitCodeProcess(impl->wp.process, &code);
        impl->exited = true;
        if (on_exit) {
            rt::JsScope js;
            try {
                on_exit(static_cast<int>(code), std::nullopt);
            } catch (...) {
                rt::report_background_error("child exit handler");
            }
        }
    });
}

std::shared_ptr<Child> spawn(const std::string& file, const std::vector<std::string>& args, const SpawnOptions& opts) {
    auto impl = std::make_unique<Child::Impl>();
    impl->wp = start_process(file, args, opts.cwd, opts.env, opts.pipe_stdin, opts.pipe_stdout, opts.pipe_stderr,
                             false, opts.shell);
    return std::make_shared<Child>(std::move(impl));
}

std::optional<int> spawn_detached(const std::string& file, const std::vector<std::string>& args, const SpawnOptions& opts) {
    try {
        WinProcess wp = start_process(file, args, opts.cwd, opts.env, false, false, false, true, opts.shell);
        ::CloseHandle(wp.process);
        return static_cast<int>(wp.pid);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool pid_alive(int pid) {
    if (pid <= 0) return false;
    HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return ::GetLastError() == ERROR_ACCESS_DENIED;  // exists but not ours
    DWORD code = 0;
    const bool alive = ::GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    ::CloseHandle(h);
    return alive;
}

bool kill_pid(int pid, bool) {
    HANDLE h = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (!h) return false;
    const bool ok = ::TerminateProcess(h, 1) != 0;
    ::CloseHandle(h);
    return ok;
}

int self_pid() { return static_cast<int>(::GetCurrentProcessId()); }

int parent_pid() {
    const DWORD me = ::GetCurrentProcessId();
    HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    int ppid = 0;
    for (BOOL ok = ::Process32FirstW(snap, &e); ok; ok = ::Process32NextW(snap, &e)) {
        if (e.th32ProcessID == me) {
            ppid = static_cast<int>(e.th32ParentProcessID);
            break;
        }
    }
    ::CloseHandle(snap);
    return ppid;
}

std::string self_exe() {
    std::wstring buf(32768, L'\0');
    const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return narrow(buf);
}

#else  // POSIX

namespace {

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
Started start_process(const std::string& file, const std::vector<std::string>& args, const std::optional<std::string>& cwd,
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

RunResult run(const std::string& file, const std::vector<std::string>& args, const RunOptions& opts) {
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

std::shared_ptr<Child> spawn(const std::string& file, const std::vector<std::string>& args, const SpawnOptions& opts) {
    auto impl = std::make_unique<Child::Impl>();
    impl->s = start_process(file, args, opts.cwd, opts.env, opts.pipe_stdin, opts.pipe_stdout, opts.pipe_stderr, false,
                            opts.shell);
    return std::make_shared<Child>(std::move(impl));
}

std::optional<int> spawn_detached(const std::string& file, const std::vector<std::string>& args, const SpawnOptions& opts) {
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

#endif

std::string run_checked(const std::string& file, const std::vector<std::string>& args, const RunOptions& opts) {
    const RunResult r = run(file, args, opts);
    if (r.error) throw std::runtime_error(*r.error);
    if (r.timed_out) throw std::runtime_error("Command timed out: " + file);
    if (!r.status || *r.status != 0) {
        throw std::runtime_error("Command failed: " + file + " (" +
                                 (r.status ? "exit " + std::to_string(*r.status) : "signal " + std::to_string(r.signal.value_or(0))) +
                                 ")" + (r.err.empty() ? "" : ": " + r.err.substr(0, 400)));
    }
    return r.out;
}

std::optional<std::string> which(const std::string& name, const Env* env_in) {
    const Env env = env_in ? *env_in : current_env();
#ifdef _WIN32
    const char sep = ';';
    std::vector<std::string> exts{""};
    std::string pathext = env_get(env, "PATHEXT");
    if (pathext.empty()) pathext = ".COM;.EXE;.BAT;.CMD";
    {
        std::size_t s = 0;
        while (s <= pathext.size()) {
            const auto k = pathext.find(';', s);
            const std::string e = pathext.substr(s, k == std::string::npos ? std::string::npos : k - s);
            if (!e.empty()) exts.push_back(e);
            if (k == std::string::npos) break;
            s = k + 1;
        }
    }
#else
    const char sep = ':';
    const std::vector<std::string> exts{""};
#endif
    auto check = [&](const fs::path& base) -> std::optional<std::string> {
        for (const auto& e : exts) {
            fs::path c = base;
            c += platform::to_fs_path(e);
            if (is_file(c)) {
#ifndef _WIN32
                if (::access(c.c_str(), X_OK) != 0) continue;
#endif
                return platform::from_fs_path(c);
            }
        }
        return std::nullopt;
    };
    const fs::path np = platform::to_fs_path(name);
    if (name.find('/') != std::string::npos
#ifdef _WIN32
        || name.find('\\') != std::string::npos
#endif
    )
        return check(np);
    const std::string path = env_get(env, "PATH");
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto k = path.find(sep, start);
        const std::string dir = path.substr(start, k == std::string::npos ? std::string::npos : k - start);
        if (!dir.empty())
            if (auto r = check(platform::to_fs_path(dir) / np)) return r;
        if (k == std::string::npos) break;
        start = k + 1;
    }
    return std::nullopt;
}

}  // namespace lictor::proc
