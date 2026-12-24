// Domain: local-agent
#pragma once
// src/local-agent/compaction.ts: conversation size estimate + compaction.
#include <functional>
#include <string>
#include <vector>

#include "lictor/local_agent/ollama.hpp"

namespace lictor::local_agent {

double estimate_text_tokens(const std::string& text);
double estimate_tokens(const std::vector<ChatMessage>& messages);

struct CompactionConfig {
    double context_tokens = 0;
    double compact_ratio = 0;
    double keep_recent = 0;
};

bool should_compact(const std::vector<ChatMessage>& messages, const CompactionConfig& cfg);

struct CompactionResult {
    std::vector<ChatMessage> messages;
    std::string summary;  // empty on no-op
    double dropped = 0;   // messages folded into the summary
};

// May throw; compact() falls back to truncation when it does or returns "".
using Summarizer = std::function<std::string(const std::vector<ChatMessage>&)>;

CompactionResult compact(const std::vector<ChatMessage>& messages, const CompactionConfig& cfg,
                         const Summarizer& summarize);
std::vector<ChatMessage> build_summary_messages(const std::vector<ChatMessage>& to_summarize);

}  // namespace lictor::local_agent
