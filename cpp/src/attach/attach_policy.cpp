// Domain: bridge-attach
// src/attach/attach-policy.ts
#include "lictor/attach/attach_policy.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace lictor::attach {

namespace {

std::optional<std::string> env_get(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    if (it == env.end()) return std::nullopt;
    return it->second;
}

// env.X?.trim() (nullopt when unset)
std::optional<std::string> env_trim(const proc::Env& env, const char* key) {
    const auto v = env_get(env, key);
    if (!v) return std::nullopt;
    return str::trim(*v);
}

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::optional<long long> parse_pid(const std::optional<std::string>& raw) {
    if (!raw || raw->empty()) return std::nullopt;
    const std::string t = str::trim(*raw);
    if (!all_digits(t)) return std::nullopt;
    const double pid = std::strtod(t.c_str(), nullptr);  // Number(): correctly rounded
    if (!(pid > 0) || pid > 9007199254740991.0) return std::nullopt;
    return static_cast<long long>(pid);
}

bool nonblank_string(const Json* v) { return v && v->is_string() && !str::trim(v->as_string()).empty(); }

}  // namespace

bool is_valid_claude_session_id(const std::string& v) {
    if (v.empty() || v.size() > 128) return false;
    auto alnum = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!alnum(v[0])) return false;
    return std::all_of(v.begin() + 1, v.end(), [&](char c) { return alnum(c) || c == '_' || c == '-'; });
}

bool is_valid_claude_session_id(const Json* value) {
    return value && value->is_string() && is_valid_claude_session_id(value->as_string());
}

std::vector<std::string> attach_kinds(const proc::Env& env) {
    const auto raw = env_trim(env, "LICTOR_ATTACH_KINDS");
    if (!raw || raw->empty()) return kDefaultAttachKinds;
    std::vector<std::string> out;
    for (const auto& kind : str::split(*raw, ",")) {
        std::string k = str::trim(kind);
        if (!k.empty()) out.push_back(std::move(k));
    }
    return out;
}

AttachDecision decide_attach(const proc::Env& env, const Json& input, const std::string& fallback_cwd) {
    auto skip = [](const char* reason) { return AttachDecision{false, {}, reason}; };
    // `lictor claude` 配下は既に sidecar を持つ。 二重に起こさない。
    if (const auto port = env_trim(env, "LICTOR_PORT"); port && !port->empty()) return skip("already-wrapped");
    const auto attach_flag = env_get(env, "LICTOR_ATTACH");
    if (attach_flag == "0") return skip("disabled");
    if (env_get(env, "LICTOR_DISABLE_CONCORDIA") == "1") return skip("concordia-disabled");
    auto kind = env_trim(env, "CLAUDE_CODE_ENVIRONMENT_KIND");
    if (kind && kind->empty()) kind.reset();
    // LICTOR_ATTACH=1 は種別を問わず明示的に attach させる (手元での検証用)。
    if (attach_flag != "1") {
        const auto kinds = attach_kinds(env);
        if (!kind || std::find(kinds.begin(), kinds.end(), *kind) == kinds.end()) return skip("not-target-kind");
    }
    if (input.is_null()) throw std::runtime_error("Cannot read properties of null (reading 'session_id')");
    const Json* sid = input.is_object() ? input.find("session_id") : nullptr;
    if (!is_valid_claude_session_id(sid)) return skip("no-session-id");
    const auto claude_pid = parse_pid(env_get(env, "CLAUDE_PID"));
    if (!claude_pid) return skip("no-claude-pid");
    const Json* cwd = input.find("cwd");
    const Json* transcript = input.find("transcript_path");
    const Json* model = input.find("model");
    AttachDecision d;
    d.attach = true;
    d.target.claude_session_id = sid->as_string();
    d.target.claude_pid = *claude_pid;
    d.target.cwd = nonblank_string(cwd) ? cwd->as_string() : fallback_cwd;
    if (nonblank_string(transcript)) d.target.transcript_path = transcript->as_string();
    d.target.environment_kind = kind;
    if (nonblank_string(model)) d.target.model = str::trim(model->as_string());
    return d;
}

}  // namespace lictor::attach
