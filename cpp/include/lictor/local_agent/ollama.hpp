// Domain: local-agent
#pragma once
// src/local-agent/ollama.ts: OpenAI-compatible /v1/chat/completions client
// (Ollama / vLLM / LM Studio).
//
// Port difference: lictor::http (Portus fetch) has no streaming body API, so
// chat_stream reads the whole SSE response and then feeds on_token one delta
// at a time. The returned text and the deltas are the same; the deltas just
// arrive together at the end instead of as they are generated.
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor::local_agent {

// role: "system" | "user" | "assistant"
struct ChatMessage {
    std::string role;
    std::string content;
};
Json chat_messages_json(std::span<const ChatMessage> messages);

struct OllamaClientOptions {
    std::string base_url;
    std::string model;
    std::string api_key;
    double max_tokens = 0;
    double timeout_ms = 0;
};

// Throws std::runtime_error ("local LLM http <status>: ...", "fetch failed",
// "This operation was aborted").
std::string chat_stream(std::span<const ChatMessage> messages, const OllamaClientOptions& opts,
                        const std::function<void(const std::string&)>& on_token);
std::string chat(std::span<const ChatMessage> messages, const OllamaClientOptions& opts);

}  // namespace lictor::local_agent
