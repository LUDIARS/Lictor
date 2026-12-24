// Domain: context-injection
// src/delegation-inject.ts
#include "lictor/delegation_inject.hpp"

#include <cmath>
#include <memory>
#include <regex>

#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

constexpr std::size_t kMaxPromptBytes = 512 * 1024;
constexpr double kDefaultInjectDelayMs = 2500;
constexpr long long kDefaultInjectVerifyMs = 45'000;
constexpr long long kDefaultInjectMaxAttempts = 3;
constexpr long long kMaxTimerDelayMs = 2'147'483'647;
constexpr long long kMaxInjectAttempts = 10;
const std::string kClearInputKey(1, '\x15');

std::optional<std::string> env_get(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    if (it == env.end()) return std::nullopt;
    return it->second;
}

std::optional<std::string> env_trimmed(const proc::Env& env, const char* key) {
    const auto v = env_get(env, key);
    if (!v) return std::nullopt;
    std::string t = str::trim(*v);
    if (t.empty()) return std::nullopt;
    return t;
}

constexpr double kMaxSafeInteger = 9007199254740991.0;

bool is_safe_integer(double v) { return std::isfinite(v) && std::trunc(v) == v && std::fabs(v) <= kMaxSafeInteger; }

long long bounded_integer(const std::optional<std::string>& raw, long long fallback, long long min, long long max) {
    if (!raw || str::trim(*raw).empty()) return fallback;
    const auto value = str::to_number(*raw);
    if (!value || !is_safe_integer(*value)) return fallback;
    const double v = *value;
    return v >= static_cast<double>(min) && v <= static_cast<double>(max) ? static_cast<long long>(v) : fallback;
}

long long bounded_integer(const std::optional<double>& raw, long long fallback, long long min, long long max) {
    if (!raw) return fallback;
    const double v = *raw;
    if (!is_safe_integer(v)) return fallback;
    return v >= static_cast<double>(min) && v <= static_cast<double>(max) ? static_cast<long long>(v) : fallback;
}

// setTimeout's delay coercion (Node: out of [1, TIMEOUT_MAX] becomes 1).
int timer_ms(double ms) {
    if (!(ms >= 1 && ms <= 2147483647.0)) return 1;
    return static_cast<int>(ms);
}

}  // namespace

Json delegation_session_metadata(const proc::Env& env) {
    Json meta = Json::object();
    const auto run_id = env_trimmed(env, kDelegationRunIdEnv);
    const auto call_name = env_trimmed(env, kDelegationCallNameEnv);
    const auto parent = env_trimmed(env, kDelegationParentSessionEnv);
    if (run_id) meta.set("delegation_run_id", *run_id);
    if (call_name) meta.set("delegation_call_name", *call_name);
    if (parent) meta.set("delegation_parent_session_id", *parent);
    return meta;
}
Json delegation_session_metadata() { return delegation_session_metadata(proc::current_env()); }

std::optional<std::string> delegation_prompt_path(const proc::Env& env) { return env_trimmed(env, kDelegationPromptEnv); }
std::optional<std::string> delegation_prompt_path() { return delegation_prompt_path(proc::current_env()); }

double delegation_inject_delay_ms(const proc::Env& env) {
    const auto raw = env_get(env, "LICTOR_DELEGATION_INJECT_DELAY_MS");
    const auto v = str::to_number(raw ? *raw : "2500");
    return v && std::isfinite(*v) && *v >= 0 ? *v : kDefaultInjectDelayMs;
}
double delegation_inject_delay_ms() { return delegation_inject_delay_ms(proc::current_env()); }

std::string sanitize_delegation_prompt(const std::string& raw) {
    static const std::regex ansi("\x1b\\[[0-9;?]*[ -/]*[@-~]", std::regex::ECMAScript);
    const std::string no_ansi = std::regex_replace(raw, ansi, "");
    // \r\n? -> \n
    std::string no_cr;
    no_cr.reserve(no_ansi.size());
    for (std::size_t i = 0; i < no_ansi.size(); ++i) {
        if (no_ansi[i] == '\r') {
            no_cr += '\n';
            if (i + 1 < no_ansi.size() && no_ansi[i + 1] == '\n') ++i;
        } else {
            no_cr += no_ansi[i];
        }
    }
    // [\x00-\x08\x0B-\x1F\x7F]
    std::string cleaned;
    cleaned.reserve(no_cr.size());
    for (char ch : no_cr) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c <= 0x08 || (c >= 0x0B && c <= 0x1F) || c == 0x7F) continue;
        cleaned += ch;
    }
    // .replace(/\s+$/u, ""): trim() of "x" + s keeps the leading side intact.
    const std::string trimmed = str::trim("x" + cleaned).substr(1);
    if (trimmed.size() <= kMaxPromptBytes) return trimmed;
    return encode_utf8(decode_utf8_lossy(std::string_view(trimmed).substr(0, kMaxPromptBytes)));
}

std::optional<LoadedDelegationPrompt> load_delegation_prompt(const proc::Env& env,
                                                             const std::function<std::string(const std::string&)>& read_file) {
    const auto path = delegation_prompt_path(env);
    if (!path) return std::nullopt;
    std::string raw;
    try {
        if (read_file) {
            raw = read_file(*path);
        } else {
            const auto t = fsx::read_text(*path);
            if (!t) return std::nullopt;
            raw = *t;
        }
    } catch (...) {
        return std::nullopt;
    }
    const std::string text = sanitize_delegation_prompt(raw);
    if (text.empty()) return std::nullopt;
    return LoadedDelegationPrompt{*path, text};
}
std::optional<LoadedDelegationPrompt> load_delegation_prompt() { return load_delegation_prompt(proc::current_env()); }

long long delegation_inject_verify_ms(const proc::Env& env) {
    return bounded_integer(env_get(env, "LICTOR_DELEGATION_INJECT_VERIFY_MS"), kDefaultInjectVerifyMs, 0,
                           kMaxTimerDelayMs);
}
long long delegation_inject_verify_ms() { return delegation_inject_verify_ms(proc::current_env()); }

long long delegation_inject_max_attempts(const proc::Env& env) {
    return bounded_integer(env_get(env, "LICTOR_DELEGATION_INJECT_MAX_ATTEMPTS"), kDefaultInjectMaxAttempts, 1,
                           kMaxInjectAttempts);
}
long long delegation_inject_max_attempts() { return delegation_inject_max_attempts(proc::current_env()); }

namespace {

struct InjectorState : std::enable_shared_from_this<InjectorState> {
    DelegationInjectorDeps deps;
    std::function<void(std::function<void()>, double)> set_timeout_fn;
    long long verify_ms = 0;
    long long max_attempts = 1;
    bool armed = false;
    bool done = false;
    bool accepted = false;
    int attempts = 0;

    void paste() {
        if (accepted) return;
        if (attempts > 0) {
            try {
                if (deps.clear_input) deps.clear_input(kClearInputKey);
            } catch (...) {
                // pty may be closing; clearing is best-effort.
            }
        }
        attempts += 1;
        done = true;
        try {
            deps.submit(deps.prompt.text);
        } catch (...) {
            // pty may be closing; inject is best-effort.
        }
        if (!(verify_ms > 0) || attempts >= max_attempts) return;
        auto self = shared_from_this();
        set_timeout_fn(
            [self] {
                if (self->accepted) return;
                try {
                    if (self->deps.log)
                        self->deps.log("delegation inject: no user turn " + std::to_string(self->verify_ms) +
                                       "ms after attempt " + std::to_string(self->attempts) +
                                       "; re-sending the prompt");
                } catch (...) {
                    // diagnostics must not prevent a best-effort retry.
                }
                self->paste();
            },
            static_cast<double>(verify_ms));
    }
};

}  // namespace

DelegationInjector create_delegation_injector(const DelegationInjectorDeps& deps) {
    auto st = std::make_shared<InjectorState>();
    st->deps = deps;
    st->set_timeout_fn = deps.set_timeout_fn
                             ? deps.set_timeout_fn
                             : [](std::function<void()> cb, double ms) { rt::set_timeout(timer_ms(ms), std::move(cb)); };
    st->verify_ms = bounded_integer(deps.verify_ms, 0, 0, kMaxTimerDelayMs);
    st->max_attempts = bounded_integer(deps.max_attempts, 1, 1, kMaxInjectAttempts);

    DelegationInjector inj;
    inj.notify_data = [st] {
        if (st->armed || st->done) return;
        st->armed = true;
        st->set_timeout_fn(
            [st] {
                if (st->done) return;
                st->paste();
            },
            st->deps.delay_ms);
    };
    inj.note_user_message = [st] {
        if (st->attempts > 0) st->accepted = true;
    };
    inj.injected = [st] { return st->done; };
    inj.accepted = [st] { return st->accepted; };
    inj.attempts = [st] { return st->attempts; };
    return inj;
}

}  // namespace lictor
