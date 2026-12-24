// Domain: native-runtime
#include "lictor/platform.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <shellapi.h>
#include <userenv.h>

#include "lictor/numeric.hpp"
#include "platform_detail.hpp"
#include "win_text.hpp"

namespace lictor::platform {

namespace fs = std::filesystem;

bool is_windows() { return true; }

using win::narrow;
using win::widen;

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

void unsetenv_utf8(const std::string& key) {
    // Both the process block (what children inherit) and the CRT's own copy.
    const std::wstring wkey = widen(key);
    ::SetEnvironmentVariableW(wkey.c_str(), nullptr);
    ::_wputenv_s(wkey.c_str(), L"");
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

long detail::read_stdin_chunk(char* buf, std::size_t size) {
    DWORD got = 0;
    if (!::ReadFile(::GetStdHandle(STD_INPUT_HANDLE), buf, static_cast<DWORD>(size), &got, nullptr)) return -1;
    return static_cast<long>(got);
}

bool write_fd(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const auto chunk = checked_narrow<unsigned>(std::min<std::size_t>(bytes.size(), 0x40000000u));
        const int n = ::_write(fd, bytes.data(), chunk);
        if (n < 0) return false;
        bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

std::string read_stdin_for(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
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
            const long n = detail::read_stdin_chunk(b, sizeof b);
            std::lock_guard lock(shared->mu);
            if (n <= 0) {
                shared->eof = true;
                shared->cv.notify_all();
                return;
            }
            shared->data.append(b, static_cast<std::size_t>(n));
        }
    }).detach();
    std::unique_lock lock(shared->mu);
    shared->cv.wait_until(lock, deadline, [&] { return shared->eof; });
    return shared->data;
}

}  // namespace lictor::platform
