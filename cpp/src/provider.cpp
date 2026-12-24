// Domain: codex-runtime-bridge
// src/provider.ts
#include "lictor/provider.hpp"

#include <algorithm>
#include <cmath>
#include <climits>
#include <regex>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/js_date.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/memory_loader.hpp"
#include "lictor/meta.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace np = node_path::native;

namespace {

std::optional<std::string> env_get(const proc::Env& env, const std::string& key) {
    const auto it = env.find(key);
    if (it == env.end()) return std::nullopt;
    return it->second;
}

// env.X?.trim() || fallback
std::string env_trim_or(const proc::Env& env, const std::string& key, const std::string& fallback) {
    const auto v = env_get(env, key);
    if (v) {
        std::string t = str::trim(*v);
        if (!t.empty()) return t;
    }
    return fallback;
}

// Number(process.env[key] ?? fallback)
std::optional<double> env_number(const char* key, const char* fallback) {
    const auto v = platform::getenv_utf8(key);
    return str::to_number(v ? *v : std::string(fallback));
}

// setTimeout's delay coercion (Node: out of [1, TIMEOUT_MAX] becomes 1).
int timer_ms(double ms) {
    if (!(ms >= 1 && ms <= 2147483647.0)) return 1;
    return static_cast<int>(ms);
}

// text.replace(/[\r\n]+$/, "")
std::string strip_trailing_newlines(const std::string& text) {
    std::size_t end = text.size();
    while (end > 0 && (text[end - 1] == '\r' || text[end - 1] == '\n')) --end;
    return text.substr(0, end);
}

}  // namespace

const char* skill_strategy_name(SkillStrategy s) {
    return s == SkillStrategy::ClaudeAddDir ? "claude-add-dir" : "none";
}

std::string normalize_path_for_compare(const std::string& p) {
    std::string s = str::replace_all(p, "\\", "/");
    while (!s.empty() && s.back() == '/') s.pop_back();
    return node_path::win32::js_to_lower(s);
}

namespace {
constexpr double kHeadTsGraceMs = 60'000;
}

bool codex_transcript_meta_accepts(const std::string& first_line, const TranscriptMetaCtx& ctx) {
    const bool strict = ctx.expected_originator.has_value() && !ctx.expected_originator->empty();
    const auto parsed = js::parse(first_line);
    if (!parsed) return !strict;
    if (!parsed->is_object()) return !strict;
    const Json& rec = *parsed;
    const Json* type = rec.find("type");
    if (!type || !type->is_string() || type->as_string() != "session_meta") return !strict;
    const Json* payload = rec.find("payload");
    if (!payload || !payload->is_object()) return !strict;
    const Json& p = *payload;
    std::vector<std::string> source_variants;
    if (const Json* src = p.find("source")) {
        if (src->is_string()) source_variants.push_back(src->as_string());
        else if (src->is_object())
            for (const auto& [k, _] : src->members()) source_variants.push_back(k);
    }
    const Json* orig = p.find("originator");
    const std::string originator = orig && orig->is_string() ? orig->as_string() : "";
    if (strict && originator != *ctx.expected_originator) return false;
    const auto has_variant = [&](const char* v) {
        return std::find(source_variants.begin(), source_variants.end(), v) != source_variants.end();
    };
    if (has_variant("exec") || originator == "codex_exec") return false;
    const Json* thread_source = p.find("thread_source");
    if ((thread_source && thread_source->is_string() && thread_source->as_string() == "subagent") ||
        has_variant("subagent"))
        return false;
    const Json* parent = p.find("parent_thread_id");
    if (parent && parent->is_string() && !parent->as_string().empty()) return false;
    const Json* cwd = p.find("cwd");
    if (cwd && cwd->is_string() && !cwd->as_string().empty()) {
        if (normalize_path_for_compare(cwd->as_string()) != normalize_path_for_compare(ctx.cwd)) return false;
    }
    const auto head_filter = platform::getenv_utf8("LICTOR_CODEX_HEAD_TS_FILTER");
    if (ctx.started_at_ms && !(head_filter && *head_filter == "0")) {
        const double started = *ctx.started_at_ms;
        const auto head_ts = codex_transcript_meta_started_at(first_line);
        const bool fresh_mtime =
            ctx.mtime_ms && std::isfinite(*ctx.mtime_ms) && *ctx.mtime_ms >= started - kHeadTsGraceMs;
        if (head_ts && *head_ts < started - kHeadTsGraceMs && !fresh_mtime) return false;
    }
    return true;
}

std::optional<double> codex_transcript_meta_started_at(const std::string& first_line) {
    const auto parsed = js::parse(first_line);
    if (!parsed || !parsed->is_object()) return std::nullopt;
    const Json& rec = *parsed;
    const Json* type = rec.find("type");
    if (!type || !type->is_string() || type->as_string() != "session_meta") return std::nullopt;
    const Json* payload = rec.find("payload");
    if (payload && !payload->is_object()) payload = nullptr;
    std::optional<std::string> ts;
    const Json* pts = payload ? payload->find("timestamp") : nullptr;
    const Json* rts = rec.find("timestamp");
    if (pts && pts->is_string() && !pts->as_string().empty()) ts = pts->as_string();
    else if (rts && rts->is_string() && !rts->as_string().empty()) ts = rts->as_string();
    if (!ts) return std::nullopt;
    const auto ms = js_date_parse(*ts);
    if (!ms || !std::isfinite(*ms)) return std::nullopt;
    return ms;
}

std::optional<std::string> codex_transcript_meta_session_id(const std::string& first_line) {
    const auto parsed = js::parse(first_line);
    if (!parsed || !parsed->is_object()) return std::nullopt;
    const Json& rec = *parsed;
    const Json* type = rec.find("type");
    if (!type || !type->is_string() || type->as_string() != "session_meta") return std::nullopt;
    const Json* payload = rec.find("payload");
    if (payload && !payload->is_object()) payload = nullptr;
    static const char* const kKeys[] = {"session_id", "sessionId", "conversation_id", "conversationId",
                                        "thread_id",  "threadId",  "id"};
    std::vector<const Json*> values;
    for (const char* k : kKeys) values.push_back(payload ? payload->find(k) : nullptr);
    for (const char* k : kKeys) values.push_back(rec.find(k));
    for (const Json* v : values) {
        if (v && v->is_string() && !str::trim(v->as_string()).empty()) return v->as_string();
    }
    return std::nullopt;
}

// ---- submitInject strategies ----

namespace {

double multiline_enter_delay_ms() {
    const auto v = env_number("LICTOR_INJECT_ENTER_DELAY_MS", "500");
    return v && std::isfinite(*v) && *v >= 0 ? *v : 500;
}

bool is_multiline(const std::string& text) {
    const std::string body = strip_trailing_newlines(text);
    return body.find_first_of("\r\n") != std::string::npos;
}

void submit_delayed_enter(const PtyWrite& write, const std::string& text, double delay_ms) {
    const std::string body = strip_trailing_newlines(text);
    if (!body.empty()) {
        try {
            write(body);
        } catch (...) {
            // pty may be closing; Enter は投機的に続行する
        }
    }
    rt::set_timeout(timer_ms(delay_ms), [write] {
        try {
            write("\r");
        } catch (...) {
            // swallow: pty closed before timer fired
        }
    });
}

void submit_inject_single_write(const PtyWrite& write, const std::string& text) {
    if (is_multiline(text)) {
        submit_delayed_enter(write, text, multiline_enter_delay_ms());
        return;
    }
    write(text + "\r");
}

void submit_inject_two_step(const PtyWrite& write, const std::string& text) {
    const auto delay = env_number("LICTOR_CODEX_INJECT_DELAY_MS", "30");
    const double base = delay && std::isfinite(*delay) && *delay >= 0 ? *delay : 30;
    const double ms = is_multiline(text) ? std::max(base, multiline_enter_delay_ms()) : base;
    submit_delayed_enter(write, text, ms);
}

}  // namespace

// ---- transcript dirs ----

std::string claude_config_root(const proc::Env& env) {
    return env_trim_or(env, "CLAUDE_CONFIG_DIR", np::join({platform::home_dir(), ".claude"}));
}
std::string claude_config_root() { return claude_config_root(proc::current_env()); }
std::string codex_home_root(const proc::Env& env) {
    return env_trim_or(env, "CODEX_HOME", np::join({platform::home_dir(), ".codex"}));
}
std::string codex_home_root() { return codex_home_root(proc::current_env()); }

namespace {

std::optional<std::string> claude_transcript_dir(const std::string& cwd) {
    return np::join({claude_config_root(), "projects", cwd_to_project_key(cwd)});
}
std::optional<std::string> codex_transcript_dir(const std::string&) {
    return np::join({codex_home_root(), "sessions"});
}

const std::regex& uuid_tail_re() {
    static const std::regex re(
        "([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})$",
        std::regex::ECMAScript);
    return re;
}

std::optional<std::string> extract_uuid(const std::string& basename) {
    std::smatch m;
    if (std::regex_search(basename, m, uuid_tail_re())) return m[1].str();
    return std::nullopt;
}

constexpr const char* kGrokTranscriptFilename = "updates.jsonl";

std::optional<std::string> extract_grok_uuid(const std::string& value) {
    const auto u = extract_uuid(value);
    return u && *u == value ? std::optional<std::string>(value) : std::nullopt;
}

}  // namespace

std::string grok_home_root(const proc::Env& env) {
    return env_trim_or(env, "GROK_HOME", np::join({platform::home_dir(), ".grok"}));
}
std::string grok_home_root() { return grok_home_root(proc::current_env()); }

std::string encode_grok_cwd(const std::string& cwd) {
    return str::encode_uri_component(np::resolve(platform::current_dir(), {cwd}));
}

std::string grok_transcript_dir(const std::string& cwd, const proc::Env& env) {
    return np::resolve(platform::current_dir(), {grok_home_root(env), "sessions", encode_grok_cwd(cwd)});
}
std::string grok_transcript_dir(const std::string& cwd) { return grok_transcript_dir(cwd, proc::current_env()); }

std::string grok_pinned_transcript_file(const std::string& cwd, const std::string& uuid, const proc::Env& env) {
    return contract::observe<std::string>(
        {"C-15", "ce3f5f6c", "src/provider.ts:472"}, {},
        [&] { return np::join({grok_transcript_dir(cwd, env), uuid, kGrokTranscriptFilename}); },
        [&](const std::string& result) -> contract::Verdict {
            const std::string here = platform::current_dir();
            const auto gh = env_get(env, "GROK_HOME");
            std::string home = gh ? str::trim(*gh) : "";
            if (home.empty()) home = np::resolve(here, {platform::home_dir(), ".grok"});
            const std::string expected = np::resolve(
                here, {home, "sessions", str::encode_uri_component(np::resolve(here, {cwd})), uuid, "updates.jsonl"});
            return result == expected ? contract::Verdict{}
                                      : contract::Verdict{"Grok transcript path differs from its session storage layout"};
        });
}
std::string grok_pinned_transcript_file(const std::string& cwd, const std::string& uuid) {
    return grok_pinned_transcript_file(cwd, uuid, proc::current_env());
}

std::optional<std::string> grok_session_id_from_transcript_path(const std::string& path) {
    return contract::observe<std::optional<std::string>>(
        {"C-18", "58ff5617", "src/provider.ts:480"}, {},
        [&]() -> std::optional<std::string> {
            // path.split(/[\\/]/)
            std::vector<std::string> parts;
            std::string cur;
            for (char c : path) {
                if (c == '\\' || c == '/') {
                    parts.push_back(cur);
                    cur.clear();
                } else {
                    cur += c;
                }
            }
            parts.push_back(cur);
            std::optional<std::string> filename, session_dir;
            if (!parts.empty()) {
                filename = parts.back();
                parts.pop_back();
            }
            if (!parts.empty()) {
                session_dir = parts.back();
                parts.pop_back();
            }
            return filename == kGrokTranscriptFilename && session_dir && !session_dir->empty()
                       ? extract_grok_uuid(*session_dir)
                       : std::nullopt;
        },
        [&](const std::optional<std::string>& result) -> contract::Verdict {
            static const std::regex re(
                R"((?:^|[\\/])([a-f\d]{8}(?:-[a-f\d]{4}){3}-[a-f\d]{12})[\\/]updates\.jsonl$)",
                std::regex::ECMAScript | std::regex::icase);
            std::optional<std::string> expected;
            if (str::ends_with(path, "updates.jsonl")) {
                std::smatch m;
                if (std::regex_search(path, m, re)) expected = m[1].str();
            }
            return result == expected
                       ? contract::Verdict{}
                       : contract::Verdict{"Grok discovery accepted a sibling log or missed the parent session ID"};
        });
}

ProviderConfig make_local_llm_provider(const LocalLlmProviderOptions& opts) {
    ProviderConfig p;
    p.name = opts.name;
    p.binary = opts.binary;
    p.binary_env_var = opts.binary_env_var;
    p.spawn_args = opts.spawn_args;
    p.skill_strategy = SkillStrategy::None;
    p.supports_skills = false;
    p.concordia_provider = "local-llm";
    p.display_name = opts.display_name;
    p.submit_inject = submit_inject_single_write;
    auto sessions_dir = opts.sessions_dir;
    p.transcript_dir = [sessions_dir](const std::string& cwd, const proc::Env*) -> std::optional<std::string> {
        return sessions_dir(cwd);
    };
    p.extract_session_id = extract_uuid;
    p.supports_session_pin = false;
    p.uses_filename_session_lock = true;
    return p;
}

std::vector<std::string> grok_default_install_paths(const proc::Env& env, const std::string& platform) {
    return contract::observe<std::vector<std::string>>(
        {"C-14", "4f62ec97", "src/provider.ts:500"}, {},
        [&]() -> std::vector<std::string> {
            if (platform == "win32") {
                const auto profile = env_get(env, "USERPROFILE");
                const std::string t = profile ? str::trim(*profile) : "";
                if (t.empty()) return {};
                return {node_path::win32::join({t, ".grok", "bin", "grok.exe"})};
            }
            const auto home = env_get(env, "HOME");
            const std::string t = home ? str::trim(*home) : "";
            if (t.empty()) return {};
            return {node_path::join({t, ".grok", "bin", "grok"})};
        },
        [&](const std::vector<std::string>& result) -> contract::Verdict {
            const bool windows = platform == "win32";
            const auto raw = env_get(env, windows ? "USERPROFILE" : "HOME");
            const std::string home = raw ? str::trim(*raw) : "";
            if (home.empty()) {
                return result.empty() ? contract::Verdict{}
                                      : contract::Verdict{"Grok install path requires a home directory"};
            }
            const std::string expected = windows ? node_path::win32::join({home, ".grok", "bin", "grok.exe"})
                                                 : node_path::join({home, ".grok", "bin", "grok"});
            return result.size() == 1 && result[0] == expected
                       ? contract::Verdict{}
                       : contract::Verdict{"Grok install path does not match the platform"};
        });
}

std::vector<std::string> agy_default_install_paths(const proc::Env& env, const std::string& platform) {
    if (platform != "win32") return {};
    const auto v = env_get(env, "LOCALAPPDATA");
    const std::string local = str::trim(v ? *v : "");
    if (local.empty()) return {};
    return {node_path::win32::join({local, "agy", "bin", "agy.exe"})};
}

namespace {

std::vector<ProviderConfig> build_providers() {
    std::vector<ProviderConfig> out;
    const auto pin_args = [](const std::string& uuid) { return std::vector<std::string>{"--session-id", uuid}; };
    const auto no_dir = [](const std::string&, const proc::Env*) -> std::optional<std::string> { return std::nullopt; };
    const auto no_id = [](const std::string&) -> std::optional<std::string> { return std::nullopt; };
    {
        ProviderConfig p;
        p.name = "claude";
        p.binary = "claude";
        p.skill_strategy = SkillStrategy::ClaudeAddDir;
        p.supports_skills = true;
        p.concordia_provider = "claude-code";
        p.display_name = "Claude Code";
        p.submit_inject = submit_inject_single_write;
        p.initial_prompt_args = [](const std::string& prompt) { return std::vector<std::string>{"--", prompt}; };
        p.transcript_dir = [](const std::string& cwd, const proc::Env*) { return claude_transcript_dir(cwd); };
        p.extract_session_id = extract_uuid;
        p.supports_session_pin = true;
        p.session_pin_args = pin_args;
        p.pinned_transcript_file = [](const std::string& cwd, const std::string& uuid,
                                      const proc::Env*) -> std::optional<std::string> {
            const auto dir = claude_transcript_dir(cwd);
            return dir ? std::optional<std::string>(np::join({*dir, uuid + ".jsonl"})) : std::nullopt;
        };
        out.push_back(std::move(p));
    }
    {
        ProviderConfig p;
        p.name = "codex";
        p.binary = "codex";
        p.skill_strategy = SkillStrategy::None;
        p.supports_skills = false;
        p.concordia_provider = "codex-cli";
        p.display_name = "OpenAI Codex";
        p.submit_inject = submit_inject_two_step;
        p.transcript_dir = [](const std::string& cwd, const proc::Env*) { return codex_transcript_dir(cwd); };
        p.extract_session_id = extract_uuid;
        p.supports_session_pin = false;
        p.transcript_meta_accepts = codex_transcript_meta_accepts;
        p.transcript_meta_session_id = codex_transcript_meta_session_id;
        p.transcript_meta_started_at = codex_transcript_meta_started_at;
        out.push_back(std::move(p));
    }
    {
        ProviderConfig p;
        p.name = "gemini";
        p.binary = "gemini";
        p.skill_strategy = SkillStrategy::None;
        p.supports_skills = false;
        p.concordia_provider = "gemini-cli";
        p.display_name = "Gemini CLI";
        p.submit_inject = submit_inject_single_write;
        p.transcript_dir = no_dir;
        p.extract_session_id = no_id;
        p.supports_session_pin = false;
        out.push_back(std::move(p));
    }
    {
        ProviderConfig p;
        p.name = "agy";
        p.binary = "agy";
        p.binary_env_var = "LICTOR_AGY_BIN";
        p.default_install_paths = agy_default_install_paths;
        p.skill_strategy = SkillStrategy::None;
        p.supports_skills = false;
        p.concordia_provider = "antigravity-cli";
        p.display_name = "Antigravity CLI";
        p.submit_inject = submit_inject_single_write;
        p.transcript_dir = no_dir;
        p.extract_session_id = no_id;
        p.supports_session_pin = false;
        out.push_back(std::move(p));
    }
    {
        ProviderConfig p;
        p.name = "grok";
        p.binary = "grok";
        p.binary_env_var = "LICTOR_GROK_BIN";
        p.default_install_paths = [](const proc::Env& env, const std::string& platform) {
            return grok_default_install_paths(env, platform);
        };
        p.skill_strategy = SkillStrategy::None;
        p.supports_skills = false;
        p.concordia_provider = "grok-cli";
        p.display_name = "Grok CLI";
        p.submit_inject = submit_inject_two_step;
        p.transcript_dir = [](const std::string& cwd, const proc::Env* env) -> std::optional<std::string> {
            return env ? grok_transcript_dir(cwd, *env) : grok_transcript_dir(cwd);
        };
        p.extract_session_id = extract_grok_uuid;
        p.supports_session_pin = true;
        p.session_pin_args = pin_args;
        p.pinned_transcript_file = [](const std::string& cwd, const std::string& uuid,
                                      const proc::Env* env) -> std::optional<std::string> {
            return env ? grok_pinned_transcript_file(cwd, uuid, *env) : grok_pinned_transcript_file(cwd, uuid);
        };
        out.push_back(std::move(p));
    }
    out.push_back(make_local_llm_provider({
        .name = "gemma4-12",
        .binary = "famulus",
        .display_name = "Local LLM (Famulus / Ollama)",
        .sessions_dir = [](const std::string&) { return np::join({platform::home_dir(), ".famulus", "sessions"}); },
        .binary_env_var = "LICTOR_FAMULUS_BIN",
        .spawn_args = std::vector<std::string>{"run"},
    }));
    return out;
}

}  // namespace

const std::vector<ProviderConfig>& providers() {
    static const std::vector<ProviderConfig> list = build_providers();
    return list;
}

const ProviderConfig* get_provider(const std::string& name) {
    const auto& list = providers();
    const auto find = [&](const std::string& n) -> const ProviderConfig* {
        for (const auto& p : list)
            if (p.name == n) return &p;
        return nullptr;
    };
    if (const auto* p = find(name)) return p;
    // PROVIDER_ALIASES
    if (name == "local") return find("gemma4-12");
    return nullptr;
}

bool is_on_path(const std::string& binary, const proc::Env& env, const std::function<bool(const std::string&)>& exists,
                const std::string& platform) {
    const bool is_win = platform == "win32";
    std::optional<std::string> path_value;
    for (const auto& [k, v] : env) {
        const bool hit = is_win ? str::to_lower_ascii(k) == "path" : k == "PATH";
        if (hit) {
            path_value = v;
            break;
        }
    }
    const std::string pv = path_value.value_or("");
    std::vector<std::string> dirs;
    for (const auto& raw : str::split(pv, is_win ? ";" : ":")) {
        std::string d = str::trim(raw);
        if (d.size() >= 2 && d.front() == '"' && d.back() == '"' && d.find_first_of("\r\n") == std::string::npos)
            d = d.substr(1, d.size() - 2);
        if (!d.empty()) dirs.push_back(d);
    }
    std::vector<std::string> exts{""};
    if (is_win) {
        const auto pe = env_get(env, "PATHEXT");
        for (const auto& e : str::split(pe ? *pe : ".COM;.EXE;.BAT;.CMD", ";")) {
            std::string t = str::trim(e);
            if (!t.empty()) exts.push_back(t);
        }
    }
    for (const auto& dir : dirs) {
        for (const auto& ext : exts) {
            const std::string cand =
                is_win ? node_path::win32::join({dir, binary + ext}) : node_path::join({dir, binary + ext});
            if (exists(cand)) return true;
        }
    }
    return false;
}

std::string resolve_binary(const ProviderConfig& provider, const proc::Env& env, const ResolveBinaryDeps& deps) {
    if (provider.binary_env_var && !provider.binary_env_var->empty()) {
        const auto v = env_get(env, *provider.binary_env_var);
        const std::string override_value = str::trim(v ? *v : "");
        if (!override_value.empty()) return override_value;
    }
    if (provider.default_install_paths) {
        const std::function<bool(const std::string&)> exists =
            deps.exists ? deps.exists : [](const std::string& p) { return fsx::exists(p); };
        const std::string platform = deps.platform ? *deps.platform : std::string(node_platform());
        if (is_on_path(provider.binary, env, exists, platform)) return provider.binary;
        for (const auto& p : provider.default_install_paths(env, platform))
            if (exists(p)) return p;
    }
    return provider.binary;
}

std::string resolve_binary(const ProviderConfig& provider) { return resolve_binary(provider, proc::current_env()); }

}  // namespace lictor
