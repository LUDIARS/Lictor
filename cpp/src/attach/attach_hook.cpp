// Domain: bridge-attach
// src/attach/attach-hook.ts
#include "lictor/attach/attach_hook.hpp"

#include <cerrno>
#include <cstdio>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "lictor/attach/attach_args.hpp"
#include "lictor/attach/attach_mailbox.hpp"
#include "lictor/attach/attach_policy.hpp"
#include "lictor/lictor_command.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor::attach {

namespace {

// attach プロセスが登録ファイルを書くまで待つ上限。
constexpr std::int64_t kAttachReadyTimeoutMs = 10'000;
constexpr int kAttachReadyPollMs = 200;

std::string open_error(int err, const std::string& path) {
    const char* code = err == ENOENT ? "ENOENT: no such file or directory"
                       : err == EACCES ? "EACCES: permission denied"
                       : err == EISDIR ? "EISDIR: illegal operation on a directory"
                       : err == ENOTDIR ? "ENOTDIR: not a directory"
                                        : "UNKNOWN: unknown error";
    return std::string(code) + ", open '" + path + "'";
}

#ifdef _WIN32
// MSVCRT argument quoting (libuv quote_cmd_arg).
std::wstring quote_arg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    if (arg.find_first_of(L"\"\\") == std::wstring::npos) return L"\"" + arg + L"\"";
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
        } else {
            out.append(backslashes, L'\\');
        }
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

void spawn_detached_with_log(const std::string& bin, std::span<const std::string> args, const std::string& cwd,
                             const std::optional<std::string>& log_path) {
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE log = INVALID_HANDLE_VALUE;
    if (log_path) {
        log = ::CreateFileW(platform::to_fs_path(*log_path).wstring().c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE) {
            const DWORD e = ::GetLastError();
            throw std::runtime_error(open_error(e == ERROR_PATH_NOT_FOUND || e == ERROR_FILE_NOT_FOUND ? ENOENT
                                                : e == ERROR_ACCESS_DENIED                               ? EACCES
                                                                                                         : -1,
                                                *log_path));
        }
    }
    HANDLE nul = ::CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                               OPEN_EXISTING, 0, nullptr);
    const std::wstring app = platform::to_fs_path(bin).wstring();
    std::wstring cmd = quote_arg(app);
    for (const auto& a : args) cmd += L" " + quote_arg(platform::to_fs_path(a).wstring());
    const std::wstring wcwd = platform::to_fs_path(cwd).wstring();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;  // windowsHide
    si.hStdInput = nul;
    si.hStdOutput = nul;
    si.hStdError = log != INVALID_HANDLE_VALUE ? log : nul;
    PROCESS_INFORMATION pi{};
    if (::CreateProcessW(app.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                         DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT, nullptr,
                         wcwd.c_str(), &si, &pi)) {
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
    }
    // A failed start surfaces in node as an async 'error' event; the record wait then times out.
    if (nul != INVALID_HANDLE_VALUE) ::CloseHandle(nul);
    if (log != INVALID_HANDLE_VALUE) ::CloseHandle(log);
}
#else
void spawn_detached_with_log(const std::string& bin, std::span<const std::string> args, const std::string& cwd,
                             const std::optional<std::string>& log_path) {
    int log_fd = -1;
    if (log_path) {
        log_fd = ::open(log_path->c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
        if (log_fd < 0) throw std::runtime_error(open_error(errno, *log_path));
    }
    const int devnull = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    std::vector<std::string> argv_s{bin};
    argv_s.insert(argv_s.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : argv_s) argv.push_back(s.data());
    argv.push_back(nullptr);
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::setsid();  // detached
        if (devnull >= 0) {
            ::dup2(devnull, 0);
            ::dup2(devnull, 1);
        }
        const int err_fd = log_fd >= 0 ? log_fd : devnull;
        if (err_fd >= 0) ::dup2(err_fd, 2);
        if (::chdir(cwd.c_str()) != 0) ::_exit(127);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    if (devnull >= 0) ::close(devnull);
    if (log_fd >= 0) ::close(log_fd);
    if (pid < 0) throw std::runtime_error("spawn " + bin + " EAGAIN");
    // child.unref(): reap it in the background so it never stays a zombie of ours.
    std::thread([pid] {
        int st = 0;
        while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }).detach();
}
#endif

// detached で `lictor attach` を起こす。 stdout は捨て、 stderr だけを log に残す。
bool spawn_attach(const AttachTarget& target, const std::optional<std::string>& log_path) {
    const auto bin = resolve_lictor_bin();
    if (!bin) return false;
    // build_attach_args starts with "attach": the executable's own subcommand.
    spawn_detached_with_log(*bin, build_attach_args(target), target.cwd, log_path);
    return true;
}

std::optional<AttachRecord> wait_for_record(const std::string& dir, const std::string& claude_session_id) {
    const std::int64_t deadline = rt::now_ms() + kAttachReadyTimeoutMs;
    while (rt::now_ms() < deadline) {
        if (auto record = read_live_attach_record(dir, claude_session_id)) return record;
        rt::sleep_ms(kAttachReadyPollMs);
    }
    return std::nullopt;
}

// Bash ツールにも LICTOR_PORT を見せる (CLAUDE_ENV_FILE は SessionStart だけが書ける)。
void export_port_to_env_file(const proc::Env& env, const AttachRecord& record) {
    const auto it = env.find("CLAUDE_ENV_FILE");
    const std::string env_file = it == env.end() ? "" : str::trim(it->second);
    if (env_file.empty()) return;
    try {
        fsx::append_text(env_file, "export LICTOR_PORT=" + std::to_string(record.port) + "\n");
    } catch (...) {
        // best-effort: lictor cli は登録ファイルから解決できる。
    }
}

}  // namespace

std::string render_attached_context(const AttachRecord& record, const std::optional<std::string>& inbox_dir) {
    const std::vector<std::string> lines = {
        "[lictor/attach] このセッションは Remote Control 経由で起動されたため、 headless の Lictor を後付けしました。",
        "- sidecar: http://127.0.0.1:" + std::to_string(record.port) + " (LICTOR_PORT 相当)",
        "- model / effort: Concordia の登録に起動時の値を載せた (変更は claude 側で行う。 Lictor は打鍵しないので切り替えない)",
        record.concordia_session_id
            ? "- Concordia 連携: 有効 (claim / task 登録 / chat / local PR 提出は通常どおり `lictor cli ...` で行う)"
            : "- Concordia 連携: 登録に失敗 (Concordia 不通)。 sidecar の Concordia 系操作は 503 になる",
        "- `lictor cli` は LICTOR_PORT が無くても、 このセッションの CLAUDE_CODE_SESSION_ID から sidecar を引く。",
        "- Lictor とのやりとりはファイルで行う (pty への打鍵・コンソール操作はしない)。",
        inbox_dir ? "- Concordia からの指示・通知は " + str::replace_all(*inbox_dir, "\\", "/") +
                        " に 1 件 1 ファイル (JSON) で置かれ、 ツール実行後・発言時・ターン終了時に hook が渡す。 hook "
                        "が無い場合はこのフォルダを直接読む。"
                  : "- Concordia からの指示・通知は郵便受けのフォルダに置かれ、 ツール実行後・発言時・ターン終了時に hook "
                    "が渡す。",
        "- 端末が無いため、 タイトル・rename・slash・keys など打鍵系の操作は使えない。",
    };
    return str::join(lines, "\n");
}

std::optional<std::string> handle_attach_hook(const std::string& raw, const proc::Env& env, const std::string& cwd) {
    Json input;
    try {
        input = Json::parse(raw);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("Unexpected token in JSON: ") + e.what());  // JSON.parse SyntaxError
    }
    const AttachDecision decision = decide_attach(env, input, cwd);
    if (!decision.attach) return std::nullopt;
    const AttachTarget& target = decision.target;
    const auto dir = resolve_attach_dir({env, target.cwd, std::nullopt});
    if (!dir) return std::nullopt;
    prepare_attach_dir(*dir);
    auto record = read_live_attach_record(*dir, target.claude_session_id);
    if (!record) {
        if (!spawn_attach(target, attach_log_path(*dir, target.claude_session_id))) return std::nullopt;
        record = wait_for_record(*dir, target.claude_session_id);
    }
    if (!record) return std::nullopt;
    export_port_to_env_file(env, *record);
    const auto paths = mailbox_paths(*dir, target.claude_session_id);
    return js::stringify(Json::object(
        {{"hookSpecificOutput",
          Json::object({{"hookEventName", "SessionStart"},
                        {"additionalContext",
                         render_attached_context(*record, paths ? std::optional<std::string>(paths->inbox)
                                                                : std::nullopt)}})}}));
}

int run_attach_hook() {
    try {
        bool too_large = false;
        const std::string raw = platform::read_stdin_all(std::size_t{256} * 1024 * 1024, too_large);
        const auto out = handle_attach_hook(encode_utf8(decode_utf8_lossy(raw)), proc::current_env(),
                                            platform::current_dir());
        if (out) platform::write_stdout(*out + "\n");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lictor attach-hook: %s\n", e.what());
    }
    return 0;
}

}  // namespace lictor::attach
