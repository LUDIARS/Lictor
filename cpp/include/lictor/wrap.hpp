// Domain: session-coordination
#pragma once
// src/wrap.ts — run a provider CLI inside a pty with the Lictor sidecar,
// Concordia registration, transcript relay and inject plumbing.
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/process.hpp"
#include "lictor/provider.hpp"

namespace lictor {

enum class CodexTransport { AppServer, Legacy };

// env.LICTOR_CODEX_TRANSPORT (default app-server). Throws on other values.
CodexTransport codex_transport(const proc::Env& env);
CodexTransport resolve_codex_transport(const proc::Env& env, bool has_delegation_prompt);
std::string codex_originator_marker(const std::optional<std::string>& session_id);
std::string normalize_pty_term(const std::optional<std::string>& raw);
// Keys that pick "Yes" in the provider's first-run workspace trust picker.
std::optional<std::vector<std::string>> detached_workspace_trust_prompt(const std::string& provider_name,
                                                                        const std::string& output);

inline constexpr const char* kChildSessionEnvKeys[] = {
    "CLAUDE_CODE_CHILD_SESSION",
    "CLAUDE_CODE_ENTRYPOINT",
    "CLAUDE_CODE_SESSION_ID",
};
proc::Env strip_child_session_env(const proc::Env& env, const ProviderConfig& provider);

// Blocks for the lifetime of the wrapped session; the process exits from the
// pty's exit handler (or /v1/shutdown). Returns only on the headless Codex
// delegation path. Throws on start-up failure. Caller holds the js lock.
void run_wrapped(std::span<const std::string> args, const ProviderConfig& provider);

}  // namespace lictor
