// Domain: context-injection
#pragma once
// src/initial-prompt.ts: pass the first request as a launch argument.
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "lictor/process.hpp"
#include "lictor/provider.hpp"

namespace lictor {

inline constexpr const char* kInitialPromptEnv = "LICTOR_INITIAL_PROMPT_FILE";
inline constexpr std::size_t kMaxInitialPromptBytes = 64 * 1024;
inline constexpr const char* kInitialPromptFilename = "initial-prompt.md";

// InitialPromptFallbackReason, kept as the TS string ("provider-unsupported", ...).
using InitialPromptFallbackReason = std::string;

enum class InitialPromptPlanKind { None, Argument, Fallback };

struct InitialPromptPlan {
    InitialPromptPlanKind kind = InitialPromptPlanKind::None;
    // Argument
    std::vector<std::string> args;
    std::string text;
    std::string staged_path;
    // Fallback
    InitialPromptFallbackReason reason;
};

struct PlanInitialPromptInput {
    proc::Env env;
    const ProviderConfig* provider = nullptr;  // only initial_prompt_args is read
    std::optional<std::string> session_dir;
    std::vector<std::string> user_args;
};

std::string normalize_prompt_text(const std::string& raw);
std::optional<std::string> initial_prompt_source_path(const proc::Env& env);
// The text of the prompt file, when it can be used.
std::optional<std::string> read_initial_prompt(const proc::Env& env);
InitialPromptPlan plan_initial_prompt(const PlanInitialPromptInput& input);

}  // namespace lictor
