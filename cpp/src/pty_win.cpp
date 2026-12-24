// Domain: native-runtime
// node-pty's WindowsTerminal (ConPTY) and the Windows process.stdin/stdout tty
// bits wrap.ts uses. See lictor/pty.hpp.
#include "lictor/pty.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <windows.h>

#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "pty_detail.hpp"

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

namespace lictor::pty {

namespace {

using Clock = std::chrono::steady_clock;
// node-pty WindowsPtyAgent: FLUSH_DATA_INTERVAL. After the process exits,
// keep reading until no output arrived for this long, then close the console.
constexpr auto kFlushDataInterval = std::chrono::milliseconds(1000);

using Hpcon = void*;
using CreatePseudoConsoleFn = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, Hpcon*);
using ResizePseudoConsoleFn = HRESULT(WINAPI*)(Hpcon, COORD);
using ClosePseudoConsoleFn = void(WINAPI*)(Hpcon);

struct ConptyApi {
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ClosePseudoConsoleFn close = nullptr;
};

const ConptyApi& conpty() {
    static const ConptyApi api = [] {
        ConptyApi a;
        if (HMODULE k = ::GetModuleHandleW(L"kernel32.dll")) {
            a.create = reinterpret_cast<CreatePseudoConsoleFn>(
                reinterpret_cast<void*>(::GetProcAddress(k, "CreatePseudoConsole")));
            a.resize = reinterpret_cast<ResizePseudoConsoleFn>(
                reinterpret_cast<void*>(::GetProcAddress(k, "ResizePseudoConsole")));
            a.close = reinterpret_cast<ClosePseudoConsoleFn>(
                reinterpret_cast<void*>(::GetProcAddress(k, "ClosePseudoConsole")));
        }
        return a;
    }();
    return api;
}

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

// node-pty windowsPtyAgent.ts argsToCommandLine (array form). Only ASCII
// characters are special, so working on UTF-8 bytes gives the same result as
// on the JS UTF-16 string.
std::string args_to_command_line(const std::string& file, const std::vector<std::string>& args) {
    std::vector<std::string> argv{file};
    argv.insert(argv.end(), args.begin(), args.end());
    std::string result;
    for (std::size_t idx = 0; idx < argv.size(); ++idx) {
        if (idx > 0) result += ' ';
        const std::string& arg = argv[idx];
        const bool first_quote = !arg.empty() && arg.front() == '"';
        const bool last_quote = !arg.empty() && arg.back() == '"';
        const bool lopsided = (!first_quote) != (!last_quote);
        const bool no_enclosing = !first_quote && !last_quote;
        const bool has_space = arg.find(' ') != std::string::npos || arg.find('\t') != std::string::npos;
        const bool quote = arg.empty() || (has_space && arg.size() > 1 && (lopsided || no_enclosing));
        if (quote) result += '"';
        std::size_t bs = 0;
        for (char p : arg) {
            if (p == '\\') {
                ++bs;
            } else if (p == '"') {
                result.append(bs * 2 + 1, '\\');
                result += '"';
                bs = 0;
            } else {
                result.append(bs, '\\');
                bs = 0;
                result += p;
            }
        }
        result.append(quote ? bs * 2 : bs, '\\');
        if (quote) result += '"';
    }
    return result;
}

bool file_exists(const std::wstring& p) {
    const DWORD attr = ::GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

// node-pty path_util::get_shell_path: the file as given, else each directory
// of this process's Path.
bool shell_path_exists(const std::string& file) {
    const std::wstring w = widen(file);
    if (file_exists(w)) return true;
    const DWORD need = ::GetEnvironmentVariableW(L"Path", nullptr, 0);
    if (need == 0) return false;
    std::wstring path(need, L'\0');
    const DWORD got = ::GetEnvironmentVariableW(L"Path", path.data(), need);
    path.resize(got);
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto semi = path.find(L';', start);
        const std::wstring dir = path.substr(start, semi == std::wstring::npos ? std::wstring::npos : semi - start);
        if (!dir.empty() && file_exists(dir + L"\\" + w)) return true;
        if (semi == std::wstring::npos) break;
        start = semi + 1;
    }
    return false;
}

std::wstring build_env_block(const proc::Env& env) {
    std::wstring block;
    for (const auto& [k, v] : env) {
        block += widen(k) + L"=" + widen(v);
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

}  // namespace

struct Pty::Impl {
    HANDLE process = nullptr;
    DWORD pid = 0;
    Hpcon hpc = nullptr;
    HANDLE in_w = nullptr;
    HANDLE out_r = nullptr;

    std::mutex mu;  // write queue, hpc lifetime
    std::condition_variable cv;
    std::deque<std::string> queue;
    bool closed = false;     // no more writes
    bool pc_closed = false;  // ClosePseudoConsole done
    bool started = false;

    std::atomic<bool> exited{false};
    std::atomic<Clock::rep> last_data{0};
    DWORD exit_code = 0;

    void close_console() {
        Hpcon h = nullptr;
        {
            std::lock_guard lock(mu);
            if (pc_closed) return;
            pc_closed = true;
            h = hpc;
        }
        if (h && conpty().close) conpty().close(h);
    }
};

Pty::Pty(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Pty::~Pty() {
    if (!impl_->started) {
        impl_->close_console();
        for (HANDLE h : {impl_->in_w, impl_->out_r, impl_->process})
            if (h) ::CloseHandle(h);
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
    if (impl_->exited) throw std::runtime_error("Cannot resize a pty that has already exited");
    std::lock_guard lock(impl_->mu);
    if (impl_->pc_closed || !conpty().resize) return;
    conpty().resize(impl_->hpc, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
}

void Pty::kill(const std::optional<std::string>& signal) {
    if (signal) throw std::runtime_error("Signals not supported on windows.");
    {
        std::lock_guard lock(impl_->mu);
        impl_->closed = true;
        impl_->queue.clear();
        impl_->cv.notify_all();
    }
    if (!impl_->exited) ::TerminateProcess(impl_->process, 1);
    rt::Await a;  // ClosePseudoConsole may wait for the reader to drain
    impl_->close_console();
}

void Pty::start() {
    auto self = shared_from_this();
    Impl* impl = impl_.get();
    {
        std::lock_guard lock(impl->mu);
        if (impl->started) return;
        impl->started = true;
    }

    // Exit watcher: wait for the process, let the output settle, then close
    // the console so the reader sees EOF.
    std::thread([self, impl] {
        ::WaitForSingleObject(impl->process, INFINITE);
        DWORD code = 0;
        ::GetExitCodeProcess(impl->process, &code);
        impl->exit_code = code;
        impl->last_data = Clock::now().time_since_epoch().count();
        impl->exited = true;
        for (;;) {
            const auto last = Clock::time_point(Clock::duration(impl->last_data.load()));
            const auto wait = last + kFlushDataInterval - Clock::now();
            if (wait <= Clock::duration::zero()) break;
            std::this_thread::sleep_for(wait);
        }
        impl->close_console();
    }).detach();

    // Writer: socket.write semantics (queued, in order, never blocks JS).
    std::thread([self, impl] {
        for (;;) {
            std::string chunk;
            {
                std::unique_lock lock(impl->mu);
                impl->cv.wait(lock, [&] { return impl->closed || !impl->queue.empty(); });
                if (impl->closed) break;
                chunk = std::move(impl->queue.front());
                impl->queue.pop_front();
            }
            std::size_t off = 0;
            while (off < chunk.size()) {
                DWORD n = 0;
                if (!::WriteFile(impl->in_w, chunk.data() + off, static_cast<DWORD>(chunk.size() - off), &n, nullptr)) break;
                off += n;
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
        DWORD n = 0;
        while (::ReadFile(impl->out_r, buf, sizeof buf, &n, nullptr) && n > 0) {
            impl->last_data = Clock::now().time_since_epoch().count();
            deliver(decoder.push(std::string_view(buf, n)));
        }
        deliver(decoder.end());
        {
            std::lock_guard lock(impl->mu);
            impl->closed = true;
            impl->queue.clear();
            impl->cv.notify_all();
        }
        while (!impl->exited) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (self->on_exit) {
            rt::JsScope js;
            try {
                self->on_exit(static_cast<int>(impl->exit_code), std::nullopt);
            } catch (...) {
                rt::report_background_error("pty exit handler");
            }
        }
    }).detach();
}

std::shared_ptr<Pty> spawn(const std::string& file, const std::vector<std::string>& args, const SpawnOptions& opts) {
    const auto& api = conpty();
    if (!api.create || !api.resize || !api.close)
        throw std::runtime_error("ConPTY is not available on this version of Windows");
    if (!shell_path_exists(file)) throw std::runtime_error("File not found: " + file);

    const proc::Env env = opts.env ? *opts.env : proc::current_env();
    std::error_code ec;
    const std::string cwd_raw = opts.cwd ? *opts.cwd : platform::current_dir();
    const std::wstring cwd =
        std::filesystem::absolute(platform::to_fs_path(cwd_raw), ec).lexically_normal().wstring();

    HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr;
    if (!::CreatePipe(&in_r, &in_w, nullptr, 0)) throw std::runtime_error("CreatePipe failed");
    if (!::CreatePipe(&out_r, &out_w, nullptr, 0)) {
        ::CloseHandle(in_r);
        ::CloseHandle(in_w);
        throw std::runtime_error("CreatePipe failed");
    }
    Hpcon hpc = nullptr;
    const HRESULT hr = api.create(COORD{static_cast<SHORT>(opts.cols), static_cast<SHORT>(opts.rows)}, in_r, out_w, 0, &hpc);
    if (FAILED(hr)) {
        for (HANDLE h : {in_r, in_w, out_r, out_w}) ::CloseHandle(h);
        throw std::runtime_error("Cannot create pseudo console, error code: " + std::to_string(static_cast<long>(hr)));
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    // Null std handles so a redirected parent stdio is not handed down; the
    // child talks to the pseudo console.
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    SIZE_T attr_size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<unsigned char> attr_buf(attr_size);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    ::InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attr_size);
    ::UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hpc, sizeof(Hpcon), nullptr,
                                nullptr);

    std::wstring cmd = widen(args_to_command_line(file, args));
    std::wstring env_block = build_env_block(env);
    PROCESS_INFORMATION pi{};
    const BOOL ok = ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                     EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, env_block.data(),
                                     cwd.c_str(), &si.StartupInfo, &pi);
    const DWORD err = ::GetLastError();
    ::DeleteProcThreadAttributeList(si.lpAttributeList);
    ::CloseHandle(in_r);
    ::CloseHandle(out_w);
    if (!ok) {
        api.close(hpc);
        ::CloseHandle(in_w);
        ::CloseHandle(out_r);
        throw std::runtime_error("Cannot create process, error code: " + std::to_string(err));
    }
    ::CloseHandle(pi.hThread);

    auto impl = std::make_unique<Pty::Impl>();
    impl->process = pi.hProcess;
    impl->pid = pi.dwProcessId;
    impl->hpc = hpc;
    impl->in_w = in_w;
    impl->out_r = out_r;
    return std::make_shared<Pty>(std::move(impl));
}

}  // namespace lictor::pty

namespace lictor::console {

namespace {

HANDLE in_handle() { return ::GetStdHandle(STD_INPUT_HANDLE); }
HANDLE out_handle() { return ::GetStdHandle(STD_OUTPUT_HANDLE); }

bool is_console(HANDLE h) {
    DWORD mode = 0;
    return h && h != INVALID_HANDLE_VALUE && ::GetFileType(h) == FILE_TYPE_CHAR && ::GetConsoleMode(h, &mode);
}

std::mutex g_mode_mu;
bool g_raw = false;

}  // namespace

bool stdin_is_tty() { return is_console(in_handle()); }

// libuv uv_tty_set_mode: RAW_VT = ENABLE_WINDOW_INPUT |
// ENABLE_VIRTUAL_TERMINAL_INPUT; NORMAL = echo + line + processed input.
bool set_raw_mode(bool raw) {
    std::lock_guard lock(g_mode_mu);
    const HANDLE h = in_handle();
    if (!is_console(h)) throw std::runtime_error("setRawMode: stdin is not a TTY");
    const bool prev = g_raw;
    DWORD flags = raw ? (ENABLE_WINDOW_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT)
                      : (ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
    if (!::SetConsoleMode(h, flags)) {
        if (!raw) throw std::runtime_error("setRawMode: SetConsoleMode failed (" + std::to_string(::GetLastError()) + ")");
        flags = ENABLE_WINDOW_INPUT;  // pre-VT consoles
        if (!::SetConsoleMode(h, flags))
            throw std::runtime_error("setRawMode: SetConsoleMode failed (" + std::to_string(::GetLastError()) + ")");
    }
    g_raw = raw;
    if (raw) enable_vt_output();
    return prev;
}

bool is_raw() {
    std::lock_guard lock(g_mode_mu);
    return g_raw;
}

void enable_vt_output() {
    const HANDLE h = out_handle();
    DWORD mode = 0;
    if (!is_console(h) || !::GetConsoleMode(h, &mode)) return;
    ::SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    ::SetConsoleOutputCP(CP_UTF8);
}

Size size() {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    const HANDLE h = out_handle();
    if (is_console(h) && ::GetConsoleScreenBufferInfo(h, &info))
        return Size{info.srWindow.Right - info.srWindow.Left + 1, info.srWindow.Bottom - info.srWindow.Top + 1};
    return Size{80, 24};
}

namespace detail {

void start_resize_watcher() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (!is_console(out_handle())) return;  // process.stdout is not a tty.WriteStream
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                emit_resize();  // emits only when the size changed
            }
        }).detach();
    });
}

void start_stdin_reader() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            const HANDLE h = in_handle();
            if (is_console(h)) {
                wchar_t buf[8192];
                std::wstring pending;  // a high surrogate waiting for its pair
                for (;;) {
                    DWORD n = 0;
                    if (!::ReadConsoleW(h, buf, static_cast<DWORD>(std::size(buf)), &n, nullptr)) break;
                    if (n == 0) continue;
                    pending.append(buf, n);
                    std::wstring ready;
                    if (!pending.empty() && pending.back() >= 0xD800 && pending.back() <= 0xDBFF) {
                        ready = pending.substr(0, pending.size() - 1);
                        pending.erase(0, pending.size() - 1);
                    } else {
                        ready.swap(pending);
                    }
                    if (!ready.empty()) deliver_stdin(pty::narrow(ready));
                }
            } else {
                char buf[65536];
                DWORD n = 0;
                while (::ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0)
                    deliver_stdin(std::string_view(buf, n));
            }
            deliver_stdin_end();
        }).detach();
    });
}

}  // namespace detail

}  // namespace lictor::console
