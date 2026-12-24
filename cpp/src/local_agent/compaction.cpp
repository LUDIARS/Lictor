// Domain: local-agent
// src/local-agent/compaction.ts
#include "lictor/local_agent/compaction.hpp"

#include <cmath>

#include "lictor/jsutil.hpp"
#include "lictor/text.hpp"

namespace lictor::local_agent {

namespace {

// Array.prototype.slice index (ToIntegerOrInfinity + clamping).
std::size_t slice_index(double i, std::size_t len) {
    if (std::isnan(i)) return 0;
    double t = std::trunc(i);
    if (t < 0) t = std::max(0.0, static_cast<double>(len) + t);
    return static_cast<std::size_t>(std::min(t, static_cast<double>(len)));
}

}  // namespace

double estimate_text_tokens(const std::string& text) {
    double t = 0;
    for (const char32_t cp : decode_utf8_lossy(text)) {
        // CJK 統合漢字 / かな / 全角記号帯はおおむね 0x3000 以上。
        t += cp >= 0x3000 ? 1 : 0.3;
    }
    return std::ceil(t);
}

double estimate_tokens(std::span<const ChatMessage> messages) {
    double t = 0;
    for (const auto& m : messages) t += 4 + estimate_text_tokens(m.content);
    return t;
}

bool should_compact(std::span<const ChatMessage> messages, const CompactionConfig& cfg) {
    return estimate_tokens(messages) > cfg.context_tokens * cfg.compact_ratio;
}

CompactionResult compact(std::span<const ChatMessage> messages, const CompactionConfig& cfg,
                         const Summarizer& summarize) {
    const std::size_t head_len = !messages.empty() && messages[0].role == "system" ? 1 : 0;
    const std::vector<ChatMessage> body(messages.begin() + static_cast<std::ptrdiff_t>(head_len), messages.end());
    if (static_cast<double>(body.size()) <= cfg.keep_recent) return CompactionResult{{messages.begin(), messages.end()}, "", 0};
    const std::size_t cut = slice_index(static_cast<double>(body.size()) - cfg.keep_recent, body.size());
    const std::vector<ChatMessage> to_summarize(body.begin(), body.begin() + static_cast<std::ptrdiff_t>(cut));
    const std::vector<ChatMessage> recent(body.begin() + static_cast<std::ptrdiff_t>(cut), body.end());

    std::string summary;
    try {
        summary = str::trim(summarize(to_summarize));
    } catch (...) {
        summary.clear();
    }
    const ChatMessage summary_msg = !summary.empty()
        ? ChatMessage{"system", "これまでの会話の要約:\n" + summary}
        : ChatMessage{"system", "(古い会話は文脈長のため省略されました)"};

    CompactionResult out;
    if (head_len) out.messages.push_back(messages[0]);
    out.messages.push_back(summary_msg);
    out.messages.insert(out.messages.end(), recent.begin(), recent.end());
    out.summary = summary;
    out.dropped = static_cast<double>(to_summarize.size());
    return out;
}

std::vector<ChatMessage> build_summary_messages(std::span<const ChatMessage> to_summarize) {
    std::vector<std::string> lines;
    for (const auto& m : to_summarize) {
        const char* who = m.role == "user" ? "ユーザ" : m.role == "assistant" ? "アシスタント" : "システム";
        lines.push_back(std::string(who) + ": " + m.content);
    }
    return {
        {"system",
         "次の会話ログを、後で文脈として参照できるよう日本語で簡潔に要約してください。"
         "要点・決定事項・ユーザの意図・未解決事項を箇条書きで。冗長な前置きは不要。"},
        {"user", str::join(lines, "\n")},
    };
}

}  // namespace lictor::local_agent
