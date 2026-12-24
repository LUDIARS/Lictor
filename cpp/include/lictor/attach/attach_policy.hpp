// Domain: bridge-attach
#pragma once
// src/attach/attach-policy.ts: whether to start a bridge attach (pure).
// Env is process.env as a map (proc::Env).
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor::attach {

inline const std::vector<std::string> kDefaultAttachKinds = {"bridge"};

struct AttachTarget {
    std::string claude_session_id;
    long long claude_pid = 0;
    std::string cwd;
    std::optional<std::string> transcript_path;
    std::optional<std::string> environment_kind;
    std::optional<std::string> model;  // hook input model, if any
};

// attach == false: reason is one of "already-wrapped" | "disabled" | "concordia-disabled" |
// "not-target-kind" | "no-session-id" | "no-claude-pid".
struct AttachDecision {
    bool attach = false;
    AttachTarget target;
    std::string reason;
};

// /^[A-Za-z0-9][A-Za-z0-9_-]{0,127}$/
bool is_valid_claude_session_id(const std::string& value);
bool is_valid_claude_session_id(const Json* value);
std::vector<std::string> attach_kinds(const proc::Env& env);
// input: the SessionStart hook JSON. Throws std::runtime_error where the TS
// threw a TypeError (input === null once the env checks pass).
AttachDecision decide_attach(const proc::Env& env, const Json& input, const std::string& fallback_cwd);

}  // namespace lictor::attach
