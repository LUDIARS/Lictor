// Domain: context-injection
#pragma once
// src/delegation-inject.ts: auto-inject of the delegation prompt.
#include <functional>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

inline constexpr const char* kDelegationPromptEnv = "CONCORDIA_DELEGATION_PROMPT_FILE";
inline constexpr const char* kDelegationRunIdEnv = "CONCORDIA_DELEGATION_RUN_ID";
inline constexpr const char* kDelegationCallNameEnv = "CONCORDIA_DELEGATION_CALL_NAME";
inline constexpr const char* kDelegationParentSessionEnv = "CONCORDIA_DELEGATION_PARENT_SESSION_ID";

// { delegation_run_id?, delegation_call_name?, delegation_parent_session_id? }
Json delegation_session_metadata(const proc::Env& env);
Json delegation_session_metadata();

std::optional<std::string> delegation_prompt_path(const proc::Env& env);
std::optional<std::string> delegation_prompt_path();
double delegation_inject_delay_ms(const proc::Env& env);
double delegation_inject_delay_ms();
std::string sanitize_delegation_prompt(const std::string& raw);

struct LoadedDelegationPrompt {
    std::string path;
    std::string text;
};

// read_file throws on failure; empty = readFileSync(p, "utf8").
std::optional<LoadedDelegationPrompt> load_delegation_prompt(
    const proc::Env& env, const std::function<std::string(const std::string&)>& read_file = {});
std::optional<LoadedDelegationPrompt> load_delegation_prompt();

long long delegation_inject_verify_ms(const proc::Env& env);
long long delegation_inject_verify_ms();
long long delegation_inject_max_attempts(const proc::Env& env);
long long delegation_inject_max_attempts();

struct DelegationInjector {
    std::function<void()> notify_data;
    std::function<void()> note_user_message;
    std::function<bool()> injected;
    std::function<bool()> accepted;
    std::function<int()> attempts;
};

struct DelegationInjectorDeps {
    LoadedDelegationPrompt prompt;
    std::function<void(const std::string& text)> submit;
    double delay_ms = 0;
    std::optional<double> verify_ms;
    std::optional<double> max_attempts;
    std::function<void(const std::string& data)> clear_input;  // optional
    std::function<void(const std::string& message)> log;       // optional
    std::function<void(std::function<void()> cb, double ms)> set_timeout_fn;  // empty = rt::set_timeout
};

DelegationInjector create_delegation_injector(const DelegationInjectorDeps& deps);

}  // namespace lictor
