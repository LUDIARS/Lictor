// Domain: bridge-attach
// src/attach/attach-delivery.ts
#include "lictor/attach/attach_delivery.hpp"

namespace lictor::attach {

bool is_delivery_event(const std::string& value) {
    return value == "PostToolUse" || value == "UserPromptSubmit" || value == "SessionStart" || value == "Stop";
}

std::optional<std::string> render_inbox_text(const MailDrain& drain) {
    if (drain.items.empty()) return std::nullopt;
    std::vector<std::string> lines = {
        "[lictor/concordia] Concordia からこのセッション宛ての指示・通知が " + std::to_string(drain.items.size()) +
            " 件届いています。",
        "ユーザーから届いた発言と同じ扱いで、 内容に従って対応してください。",
    };
    if (drain.dropped > 0) {
        lines.push_back("(郵便受けの上限を超えた古い " + str::num(drain.dropped) + " 件は捨てられました)");
    }
    for (std::size_t i = 0; i < drain.items.size(); ++i) {
        const MailItem& item = drain.items[i];
        lines.push_back("");
        lines.push_back("--- " + std::to_string(i + 1) + " (source=" + item.source.value_or("unknown") +
                        ", received_at=" + item.received_at + ") ---");
        lines.push_back(item.text);
    }
    return str::join(lines, "\n");
}

std::optional<Json> build_delivery_output(const std::string& event, const MailDrain& drain) {
    const auto text = render_inbox_text(drain);
    if (!text) return std::nullopt;
    if (event == "Stop") return Json::object({{"decision", "block"}, {"reason", *text}});
    return Json::object(
        {{"hookSpecificOutput", Json::object({{"hookEventName", event}, {"additionalContext", *text}})}});
}

}  // namespace lictor::attach
