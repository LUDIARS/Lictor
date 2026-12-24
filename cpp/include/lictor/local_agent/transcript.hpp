// Domain: local-agent
#pragma once
// src/local-agent/transcript.ts: JSONL transcript + resume.
#include <string>
#include <vector>

#include "lictor/local_agent/ollama.hpp"

namespace lictor::local_agent {

// Creates sessions_dir (throws when it cannot) and returns the JSONL path.
std::string transcript_path(const std::string& sessions_dir, const std::string& session_id);
void append_message(const std::string& path, const std::string& role, const std::string& content);
void append_compaction(const std::string& path, const std::string& summary, double dropped);
// Live working set: [summary system, ...messages after the last compaction] or all messages.
std::vector<ChatMessage> load_live_messages(const std::string& path);

}  // namespace lictor::local_agent
