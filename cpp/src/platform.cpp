// Domain: native-runtime
#include "lictor/platform.hpp"

#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <shellapi.h>
#include <userenv.h>
#else
#include <cerrno>
#include <poll.h>
#include <pwd.h>
#include <unistd.h>
#endif

namespace lictor::platform {

namespace fs = std::filesystem;

#ifdef _WIN32
namespace {

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// WTF-16 -> UTF-8; a lone surrogate becomes U+FFFD like Node's toString.
std::string narrow(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

}  // namespace

std::optional<std::string> getenv_utf8(const std::string& key) {
    // GetEnvironmentVariableW also sees the hidden per-drive "=C:" entries
    // that Node's path.win32.resolve reads.
    const std::wstring wkey = widen(key);
    ::SetLastError(ERROR_SUCCESS);
    DWORD n = ::GetEnvironmentVariableW(wkey.c_str(), nullptr, 0);
    if (n == 0) {
        if (::GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
        return std::string();
    }
    std::wstring buf(n, L'\0');
    n = ::GetEnvironmentVariableW(wkey.c_str(), buf.data(), n);
    buf.resize(n);
    return narrow(buf);
}

std::vector<std::string> args_utf8(int, char**) {
    int n = 0;
    LPWSTR* wargv = ::CommandLineToArgvW(::GetCommandLineW(), &n);
    std::vector<std::string> out;
    if (!wargv) return out;
    for (int i = 1; i < n; ++i) out.push_back(narrow(wargv[i]));
    ::LocalFree(wargv);
    return out;
}

std::string current_dir() {
    std::error_code ec;
    const auto p = fs::current_path(ec);
    return ec ? std::string(".") : from_fs_path(p);
}

std::string home_dir() {
    // os.homedir() on Windows: USERPROFILE, then the profile directory.
    if (auto v = getenv_utf8("USERPROFILE"); v && !v->empty()) return *v;
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return "";
    wchar_t buf[MAX_PATH];
    DWORD size = MAX_PATH;
    const bool ok = ::GetUserProfileDirectoryW(token, buf, &size) != 0;
    ::CloseHandle(token);
    return ok ? narrow(buf) : "";
}

fs::path to_fs_path(std::string_view utf8) { return fs::path(widen(utf8)); }
std::string from_fs_path(const fs::path& p) { return narrow(p.native()); }

void set_binary_stdio() {
    ::_setmode(::_fileno(stdin), _O_BINARY);
    ::_setmode(::_fileno(stdout), _O_BINARY);
    ::_setmode(::_fileno(stderr), _O_BINARY);
}

namespace {
long read_stdin_chunk(char* buf, std::size_t size) {
    DWORD got = 0;
    if (!::ReadFile(::GetStdHandle(STD_INPUT_HANDLE), buf, static_cast<DWORD>(size), &got, nullptr)) return -1;
    return static_cast<long>(got);
}
}  // namespace

bool write_fd(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const unsigned chunk = bytes.size() > 0x40000000u ? 0x40000000u : static_cast<unsigned>(bytes.size());
        const int n = ::_write(fd, bytes.data(), chunk);
        if (n < 0) return false;
        bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

#else  // POSIX

std::optional<std::string> getenv_utf8(const std::string& key) {
    const char* v = std::getenv(key.c_str());
    return v ? std::optional<std::string>(v) : std::nullopt;
}

std::vector<std::string> args_utf8(int argc, char** argv) { return std::vector<std::string>(argv + 1, argv + argc); }

std::string current_dir() {
    std::error_code ec;
    const auto p = fs::current_path(ec);
    return ec ? std::string(".") : p.string();
}

std::string home_dir() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;  // os.homedir()
    if (const passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_dir) return pw->pw_dir;
    return "";
}

fs::path to_fs_path(std::string_view utf8) { return fs::path(std::string(utf8)); }
std::string from_fs_path(const fs::path& p) { return p.string(); }

void set_binary_stdio() {}

namespace {
long read_stdin_chunk(char* buf, std::size_t size) {
    for (;;) {
        const ssize_t n = ::read(STDIN_FILENO, buf, size);
        if (n < 0 && errno == EINTR) continue;
        return static_cast<long>(n);
    }
}
}  // namespace

bool write_fd(int fd, std::string_view bytes) {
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

#endif

std::string read_stdin_all(std::size_t cap, bool& too_large) {
    std::string out;
    char buf[8192];
    too_large = false;
    for (;;) {
        const long n = read_stdin_chunk(buf, sizeof buf);
        if (n <= 0) break;
        if (out.size() + static_cast<std::size_t>(n) > cap) {
            too_large = true;  // keep draining so the writer never sees EPIPE
            continue;
        }
        out.append(buf, static_cast<std::size_t>(n));
    }
    return out;
}

std::string read_stdin_for(std::chrono::milliseconds timeout) {
    std::string raw;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    char buf[8192];
#ifdef _WIN32
    // A console or pipe handle cannot be polled portably: read on a helper
    // thread and stop waiting at the deadline. The thread is detached; the
    // process exits right after, which ends it.
    struct Shared {
        std::mutex mu;
        std::condition_variable cv;
        std::string data;
        bool eof = false;
    };
    auto shared = std::make_shared<Shared>();
    std::thread([shared] {
        char b[8192];
        for (;;) {
            const long n = read_stdin_chunk(b, sizeof b);
            std::lock_guard lock(shared->mu);
            if (n <= 0) {
                shared->eof = true;
                shared->cv.notify_all();
                return;
            }
            shared->data.append(b, static_cast<std::size_t>(n));
        }
    }).detach();
    (void)buf;
    std::unique_lock lock(shared->mu);
    shared->cv.wait_until(lock, deadline, [&] { return shared->eof; });
    raw = shared->data;
#else
    for (;;) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) break;
        pollfd p{STDIN_FILENO, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(left)) <= 0) break;
        const long n = read_stdin_chunk(buf, sizeof buf);
        if (n <= 0) break;
        raw.append(buf, static_cast<std::size_t>(n));
    }
#endif
    return raw;
}

void write_stdout(std::string_view bytes) {
    std::fwrite(bytes.data(), 1, bytes.size(), stdout);
    std::fflush(stdout);
}

}  // namespace lictor::platform
