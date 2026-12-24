// Domain: local-agent
// src/local-agent/config.ts
#include "lictor/local_agent/config.hpp"

#include <cmath>
#include <random>

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"

namespace lictor::local_agent {

namespace {

double num(const char* name, double fallback) {
    const auto raw = platform::getenv_utf8(name);
    const auto v = raw ? str::to_number(*raw) : std::nullopt;
    return v && std::isfinite(*v) && *v > 0 ? *v : fallback;
}

double ratio(const char* name, double fallback) {
    const auto raw = platform::getenv_utf8(name);
    const auto v = raw ? str::to_number(*raw) : std::nullopt;
    return v && std::isfinite(*v) && *v > 0 && *v <= 1 ? *v : fallback;
}

// Number.prototype.toString(36) for non-negative integers.
std::string base36(std::uint64_t n) {
    if (n == 0) return "0";
    std::string out;
    while (n > 0) {
        out.insert(out.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[n % 36]);
        n /= 36;
    }
    return out;
}

}  // namespace

std::string default_sessions_dir() {
    return node_path::native::join({platform::home_dir(), ".lictor", "local-sessions"});
}

LocalAgentConfig load_local_agent_config(const EnvGet& env_in) {
    const EnvGet env = env_in ? env_in : EnvGet([](const std::string& k) { return platform::getenv_utf8(k); });
    // env.X?.trim() || fallback
    auto trimmed = [&](const char* key) -> std::optional<std::string> {
        const auto v = env(key);
        if (!v) return std::nullopt;
        return str::trim(*v);
    };
    auto or_else = [&](const char* key, const std::string& fallback) {
        const auto v = trimmed(key);
        return v && !v->empty() ? *v : fallback;
    };

    LocalAgentConfig cfg;
    cfg.sessions_dir = or_else("LICTOR_LOCAL_SESSIONS_DIR", default_sessions_dir());
    {
        static std::mt19937_64 rng{std::random_device{}()};
        const auto rnd = static_cast<std::uint64_t>(std::floor(std::uniform_real_distribution<double>(0, 1)(rng) * 1e6));
        cfg.session_id = or_else("LICTOR_SESSION_ID",
                                 "local-" + base36(static_cast<std::uint64_t>(rt::now_ms())) + "-" + base36(rnd));
    }
    // persona があれば system に前置 (wrap が LICTOR_PERSONA_NAME を export)。
    const auto persona = trimmed("LICTOR_PERSONA_NAME");
    const std::string base_system = trimmed("LICTOR_LOCAL_SYSTEM").value_or("");
    cfg.system = persona && !persona->empty()
        ? "あなたは「" + *persona + "」というローカル AI アシスタントです。" + (base_system.empty() ? "" : "\n" + base_system)
        : base_system;

    std::string base = or_else("LICTOR_LOCAL_BASE_URL", "http://127.0.0.1:11434/v1");
    while (!base.empty() && base.back() == '/') base.pop_back();
    cfg.base_url = base;
    cfg.model = or_else("LICTOR_LOCAL_MODEL", "gemma4:12b");
    cfg.api_key = or_else("LICTOR_LOCAL_API_KEY", "");
    cfg.max_tokens = num("LICTOR_LOCAL_MAX_TOKENS", 4096);
    cfg.timeout_ms = num("LICTOR_LOCAL_TIMEOUT_MS", 300'000);
    cfg.context_tokens = num("LICTOR_LOCAL_CONTEXT_TOKENS", 131'072);
    cfg.compact_ratio = ratio("LICTOR_LOCAL_COMPACT_RATIO", 0.75);
    cfg.keep_recent = num("LICTOR_LOCAL_KEEP_RECENT", 6);
    cfg.hooks_path = or_else("LICTOR_LOCAL_HOOKS",
                             node_path::native::join({platform::home_dir(), ".lictor", "local-hooks.json"}));
    return cfg;
}

}  // namespace lictor::local_agent
