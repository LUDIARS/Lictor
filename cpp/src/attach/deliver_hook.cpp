// Domain: bridge-attach
// src/attach/deliver-hook.ts
#include "lictor/attach/deliver_hook.hpp"

#include <cstdio>

#include "lictor/attach/attach_delivery.hpp"
#include "lictor/attach/attach_mailbox.hpp"
#include "lictor/attach/attach_registry.hpp"
#include "lictor/hook_post.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor::attach {

namespace {

std::string env_trim(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    return it == env.end() ? std::string() : str::trim(it->second);
}

}  // namespace

std::optional<std::string> handle_deliver_hook(const std::string& event, const std::string& raw, const proc::Env& env,
                                               const std::string& cwd, const std::optional<std::string>& home) {
    if (!is_delivery_event(event)) return std::nullopt;
    // pty ラップ配下は Cc の inject を打鍵で受け取るので郵便受けを持たない。
    if (!env_trim(env, "LICTOR_PID").empty()) return std::nullopt;
    // 入力が無くても env の session id で引ける。
    const Json input = js::parse(raw).value_or(Json::object());
    if (input.is_null()) return std::nullopt;  // TS: null.session_id throws
    std::string sid;
    if (const auto s = js::str_field(input, "session_id")) sid = str::trim(*s);
    if (sid.empty()) sid = env_trim(env, "CLAUDE_CODE_SESSION_ID");
    if (sid.empty()) return std::nullopt;
    const auto dir = resolve_attach_dir({env, js::str_field(input, "cwd").value_or(cwd), home});
    if (!dir) return std::nullopt;
    const auto paths = mailbox_paths(*dir, sid);
    if (!paths || !fsx::exists(paths->inbox)) return std::nullopt;
    const auto output = build_delivery_output(event, take_mail(*paths));
    if (!output) return std::nullopt;
    return js::stringify(*output);
}

int run_deliver_hook(const std::vector<std::string>& args) {
    try {
        bool too_large = false;
        const std::string raw = platform::read_stdin_all(kHookMaxStdin, too_large);
        const auto out = handle_deliver_hook(args.empty() ? "" : args[0], encode_utf8(decode_utf8_lossy(raw)),
                                             proc::current_env(), platform::current_dir());
        if (out) platform::write_stdout(*out + "\n");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lictor attach-deliver: %s\n", e.what());
    }
    return 0;
}

}  // namespace lictor::attach
