// Domain: context-injection
#pragma once
// src/initial-prompt-echo.ts: drop the first inject that repeats the launch-argument prompt.
#include <functional>
#include <optional>
#include <string>

namespace lictor {

using InitialPromptForward = std::function<void(const std::string& text, const std::optional<std::string>& source)>;

struct InitialPromptEchoFilter {
    std::function<bool(const std::string& text)> is_delivered;
    InitialPromptForward submit;
};

struct InitialPromptEchoFilterOptions {
    std::optional<std::string> delivered_text;
    InitialPromptForward forward;
    std::function<void(const std::string&)> log;  // optional
};

InitialPromptEchoFilter create_initial_prompt_echo_filter(const InitialPromptEchoFilterOptions& opts);

}  // namespace lictor
