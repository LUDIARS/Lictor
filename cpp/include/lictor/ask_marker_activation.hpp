// Domain: ask-marker-relay
#pragma once
// src/ask-marker-activation.ts
#include <optional>
#include <string>
#include <vector>

namespace lictor {

struct AskMarkerActivationPlan {
    bool enabled = false;
    std::string injection;  // "none" | "claude-system-prompt"
    std::string reason;     // concordia-disabled | codex-external-steering | claude-system-prompt
                            // | session-injector-missing | provider-unsupported
};

AskMarkerActivationPlan plan_ask_marker_activation(const std::string& provider_name, bool concordia_available,
                                                   bool injector_available);
// ["--disallowedTools", "AskUserQuestion"] for an enrolled (Cc-spawned) claude session, else [].
std::vector<std::string> ask_user_question_disable_args(const std::string& provider_name,
                                                        const std::optional<std::string>& enrollment);

}  // namespace lictor
