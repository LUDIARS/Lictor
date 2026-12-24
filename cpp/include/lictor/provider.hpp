// Domain: codex-runtime-bridge
#pragma once
// src/provider.ts: provider abstraction (what binary to spawn, what features it
// supports). Function-valued fields of the TS ProviderConfig are std::function
// members; an empty std::function is the TS `undefined`.
//
// `env` parameters: NodeJS.ProcessEnv becomes proc::Env. Functions that took
// `env = process.env` have an overload without it (reads the real environment).
// A `const proc::Env*` argument that is nullptr means "not passed" (process.env).
// `platform` is the NodeJS.Platform string ("win32" / "linux" / "darwin").
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/process.hpp"

namespace lictor {

// "claude-add-dir" | "none"
enum class SkillStrategy { ClaudeAddDir, None };
// "claude-add-dir" / "none"
const char* skill_strategy_name(SkillStrategy s);

// ptyWriter (node-pty IPty.write).
using PtyWrite = std::function<void(const std::string& data)>;

// ctx of transcriptMetaAccepts.
struct TranscriptMetaCtx {
    std::string cwd;
    std::optional<double> started_at_ms;
    std::optional<double> mtime_ms;
    std::optional<std::string> expected_originator;  // nullopt = undefined / null
};

struct ProviderConfig {
    std::string name;
    std::string binary;
    std::optional<std::string> binary_env_var;
    // (env, platform) -> candidate absolute paths. Empty = undefined.
    std::function<std::vector<std::string>(const proc::Env& env, const std::string& platform)> default_install_paths;
    std::optional<std::vector<std::string>> spawn_args;
    SkillStrategy skill_strategy = SkillStrategy::None;
    bool supports_skills = false;
    std::string concordia_provider;
    std::string display_name;
    std::function<void(const PtyWrite& write, const std::string& text)> submit_inject;
    // Empty = undefined (initial prompt goes through submit_inject instead).
    std::function<std::vector<std::string>(const std::string& prompt)> initial_prompt_args;
    // nullopt = no transcript. env nullptr = process.env.
    std::function<std::optional<std::string>(const std::string& cwd, const proc::Env* env)> transcript_dir;
    std::function<std::optional<std::string>(const std::string& basename_without_ext)> extract_session_id;
    bool supports_session_pin = false;
    std::function<std::vector<std::string>(const std::string& uuid)> session_pin_args;
    std::function<std::optional<std::string>(const std::string& cwd, const std::string& uuid, const proc::Env* env)>
        pinned_transcript_file;
    std::function<bool(const std::string& first_line, const TranscriptMetaCtx& ctx)> transcript_meta_accepts;
    std::function<std::optional<std::string>(const std::string& first_line)> transcript_meta_session_id;
    std::function<std::optional<double>(const std::string& first_line)> transcript_meta_started_at;
    bool uses_filename_session_lock = false;
};

// p.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase()
std::string normalize_path_for_compare(const std::string& p);

bool codex_transcript_meta_accepts(const std::string& first_line, const TranscriptMetaCtx& ctx);
std::optional<double> codex_transcript_meta_started_at(const std::string& first_line);
std::optional<std::string> codex_transcript_meta_session_id(const std::string& first_line);

std::string claude_config_root(const proc::Env& env);
std::string claude_config_root();
std::string codex_home_root(const proc::Env& env);
std::string codex_home_root();
std::string grok_home_root(const proc::Env& env);
std::string grok_home_root();
std::string encode_grok_cwd(const std::string& cwd);
std::string grok_transcript_dir(const std::string& cwd, const proc::Env& env);
std::string grok_transcript_dir(const std::string& cwd);
// Augur contract-wrap C-15 (observe).
std::string grok_pinned_transcript_file(const std::string& cwd, const std::string& uuid, const proc::Env& env);
std::string grok_pinned_transcript_file(const std::string& cwd, const std::string& uuid);
// Augur contract-wrap C-18 (observe).
std::optional<std::string> grok_session_id_from_transcript_path(const std::string& path);

struct LocalLlmProviderOptions {
    std::string name;
    std::string binary;
    std::string display_name;
    std::function<std::string(const std::string& cwd)> sessions_dir;
    std::optional<std::string> binary_env_var;
    std::optional<std::vector<std::string>> spawn_args;
};
ProviderConfig make_local_llm_provider(const LocalLlmProviderOptions& opts);

// Augur contract-wrap C-14 (observe).
std::vector<std::string> grok_default_install_paths(const proc::Env& env, const std::string& platform);
std::vector<std::string> agy_default_install_paths(const proc::Env& env, const std::string& platform);

// PROVIDERS, in the TS declaration order: claude, codex, gemini, agy, grok, gemma4-12.
const std::vector<ProviderConfig>& providers();
// PROVIDERS[name] ?? PROVIDERS[PROVIDER_ALIASES[name]] ?? null. The pointer
// stays valid for the life of the process.
const ProviderConfig* get_provider(const std::string& name);

struct ResolveBinaryDeps {
    std::function<bool(const std::string& path)> exists;  // empty: existsSync
    std::optional<std::string> platform;                 // nullopt: process.platform
};

bool is_on_path(const std::string& binary, const proc::Env& env, const std::function<bool(const std::string&)>& exists,
                const std::string& platform);

std::string resolve_binary(const ProviderConfig& provider, const proc::Env& env, const ResolveBinaryDeps& deps = {});
std::string resolve_binary(const ProviderConfig& provider);

}  // namespace lictor
