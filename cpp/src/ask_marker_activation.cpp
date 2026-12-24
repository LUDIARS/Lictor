// Domain: ask-marker-relay
// src/ask-marker-activation.ts
#include "lictor/ask_marker_activation.hpp"

#include "lictor/jsutil.hpp"

namespace lictor {

/** @implements SPEC-ASK-MARKER-ACTIVATION */
AskMarkerActivationPlan plan_ask_marker_activation(const std::string& provider_name, bool concordia_available,
                                                   bool injector_available) {
    if (!concordia_available) return {false, "none", "concordia-disabled"};
    if (provider_name == "codex") return {true, "none", "codex-external-steering"};
    if (provider_name == "claude") {
        if (!injector_available) return {false, "none", "session-injector-missing"};
        return {true, "claude-system-prompt", "claude-system-prompt"};
    }
    return {false, "none", "provider-unsupported"};
}

/** @implements SPEC-ASK-MARKER-ACTIVATION */
std::vector<std::string> ask_user_question_disable_args(const std::string& provider_name,
                                                        const std::optional<std::string>& enrollment) {
    if (provider_name != "claude") return {};
    if (!enrollment || str::trim(*enrollment).empty()) return {};
    return {"--disallowedTools", "AskUserQuestion"};
}

}  // namespace lictor
