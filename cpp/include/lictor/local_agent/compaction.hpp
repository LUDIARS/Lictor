// Domain: local-agent
#pragma once
// src/local-agent/compaction.ts: conversation size estimate + compaction.
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "lictor/local_agent/ollama.hpp"

namespace lictor::local_agent {

double estimate_text_tokens(const std::string& text);
double estimate_tokens(std::span<const ChatMessage> messages);

struct CompactionConfig {
    double context_tokens = 0;
    double compact_ratio = 0;
    double keep_recent = 0;
};

bool should_compact(std::span<const ChatMessage> messages, const CompactionConfig& cfg);

struct CompactionResult {
    std::vector<ChatMessage> messages;
    std::string summary;  // empty on no-op
    double dropped = 0;   // messages folded into the summary
};

// May throw; compact() falls back to truncation when it does or returns "".
using Summarizer = std::function<std::string(std::span<const ChatMessage>)>;

CompactionResult compact(std::span<const ChatMessage> messages, const CompactionConfig& cfg,
                         const Summarizer& summarize);
std::vector<ChatMessage> build_summary_messages(std::span<const ChatMessage> to_summarize);

}  // namespace lictor::local_agent
