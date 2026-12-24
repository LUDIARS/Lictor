// Domain: session-coordination
// src/session-id-hook.ts
#include "lictor/session_id_hook.hpp"

#include <chrono>
#include <stdexcept>

#include "lictor/active_repos.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/platform.hpp"
#include "lictor/session_state_authority.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

// `(input[key] ?? "").trim()`: throws on a non-string, null / undefined mean "".
std::string trimmed_field(const Json& input, const char* key) {
    const Json* v = input.find(key);
    if (!v || v->is_null()) return "";
    if (!v->is_string()) throw std::runtime_error(std::string(key) + ".trim is not a function");
    return str::trim(v->as_string());
}

}  // namespace

void record_session_id_payload(const std::string& raw, const std::vector<std::string>& args, const proc::Env& env) {
    const Json input = Json::parse(raw);
    if (input.is_null()) throw std::runtime_error("null payload");
    const std::string sid = trimmed_field(input, "session_id");
    if (sid.empty()) return;
    const auto it = env.find("LICTOR_SESSION_ID");
    const std::string lictor_id = it == env.end() ? std::string() : str::trim(it->second);
    if (lictor_id.empty()) return;
    const std::string state_dir = decode_session_state_dir_argument(args).value_or(resolve_active_repos_dir(env));
    try {
        fsx::mkdirp(state_dir);
    } catch (const std::exception&) {
        // best-effort: it may exist already
    }
    fsx::write_atomic(claude_session_state_path(state_dir, lictor_id), sid);
    const std::string transcript = trimmed_field(input, "transcript_path");
    if (!transcript.empty()) fsx::write_atomic(claude_transcript_state_path(state_dir, lictor_id), transcript);
}

int run_session_id_hook(const std::vector<std::string>& args) {
    try {
        // Read stdin for at most 2 s: a SessionStart hook must never hang the launch.
        const std::string raw = platform::read_stdin_for(std::chrono::seconds(2));
        record_session_id_payload(encode_utf8(decode_utf8_lossy(raw)), args, proc::current_env());
    } catch (...) {
        // never block SessionStart
    }
    return 0;
}

}  // namespace lictor
