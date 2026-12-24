// Domain: codex-runtime-bridge
#pragma once
// src/codex-event-frames.ts — App Server completion events -> allowlisted transcript frames.
#include <optional>
#include <set>
#include <string>

#include "lictor/codex_app_server_client.hpp"
#include "lictor/transcript_sink.hpp"

namespace lictor {

struct CodexMappedFrame : TranscriptFrameInput {
    std::string dedup_key;
};

struct CodexTurnCompletion {
    std::string thread_id;
    std::string turn_id;
    std::string status;
    std::optional<std::string> error_message;
};

// params.threadId when the params are well-formed (may be ""), else nullopt.
std::optional<std::string> notification_thread_id(const CodexRpcNotification& notification);

// Converts authoritative App Server completion events to allowlisted frames.
class CodexEventFrameMapper {
public:
    explicit CodexEventFrameMapper(std::string expected_thread_id)
        : expected_thread_id_(std::move(expected_thread_id)) {}
    std::optional<CodexMappedFrame> map(const CodexRpcNotification& notification);

private:
    std::set<std::string> seen_;
    std::string expected_thread_id_;
};

std::optional<CodexTurnCompletion> parse_turn_completion(const CodexRpcNotification& notification,
                                                         const std::string& expected_thread_id);

}  // namespace lictor
