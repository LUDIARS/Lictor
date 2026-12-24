// Domain: context-injection
// src/initial-prompt-echo.ts
#include "lictor/initial_prompt_echo.hpp"

#include <memory>

#include "lictor/initial_prompt.hpp"

namespace lictor {

InitialPromptEchoFilter create_initial_prompt_echo_filter(const InitialPromptEchoFilterOptions& opts) {
    const std::string delivered = opts.delivered_text ? normalize_prompt_text(*opts.delivered_text) : "";
    auto dropped = std::make_shared<bool>(false);
    auto is_delivered = [delivered](const std::string& text) {
        return !delivered.empty() && normalize_prompt_text(text) == delivered;
    };
    InitialPromptEchoFilter f;
    f.is_delivered = is_delivered;
    f.submit = [is_delivered, dropped, forward = opts.forward, log = opts.log](
                   const std::string& text, const std::optional<std::string>& source) {
        if (!*dropped && is_delivered(text)) {
            *dropped = true;
            if (log) log("initial prompt: dropped an inject already passed as a launch argument");
            return;
        }
        forward(text, source);
    };
    return f;
}

}  // namespace lictor
