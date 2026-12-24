// Domain: session-coordination
#pragma once
// src/session-secret.ts: the per-session secret and the direct-terminal owner
// stamp that Concordia uses to tell the real session from an impostor.
// Neither value may reach a log, an error reply, a request body, or the
// environment of a wrapped child.
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

inline constexpr const char* kSessionIdHeader = "x-concordia-session-id";
inline constexpr const char* kSessionSecretHeader = "x-concordia-session-secret";
inline constexpr const char* kOwnerStampEnv = "CONCORDIA_OWNER_STAMP";
inline constexpr const char* kOwnerStampHeader = "x-concordia-owner-stamp";
inline constexpr std::size_t kOwnerStampMinLength = 32;

// Trimmed value, or nullopt when it cannot be sent as a header (control bytes)
// or, for the stamp, is shorter than kOwnerStampMinLength.
std::optional<std::string> normalize_owner_stamp(const std::optional<std::string>& value);
std::optional<std::string> normalize_session_secret(const std::optional<std::string>& value);

bool has_concordia_spawn_id(const std::optional<Json>& metadata);

// Remove every case variant of CONCORDIA_OWNER_STAMP from env and return the
// first valid value. (C-21)
std::optional<std::string> take_owner_stamp(proc::Env& env);
// The same on this process's own environment. Call it once at startup, before
// the first child process or thread that reads the environment.
std::optional<std::string> take_owner_stamp_from_process();
proc::Env strip_owner_stamp_env(const proc::Env& env);

// Headers of POST /v1/sessions: the owner stamp, only for a direct terminal
// launch (no concordia_spawn_id). (C-22)
http::Headers build_register_headers(const std::optional<Json>& metadata, const std::optional<std::string>& owner_stamp);
// Both session headers, or none when either value is missing (an older
// Concordia issues no secret). (C-23)
http::Headers build_session_auth_headers(const std::optional<std::string>& session_id,
                                         const std::optional<std::string>& session_secret);

// text with every secret replaced by "[REDACTED]". Redact before cutting text
// short: a cut can leave part of a secret that no longer matches.
std::string redact_secrets(std::string_view text, std::span<const std::optional<std::string>> secrets);

}  // namespace lictor
