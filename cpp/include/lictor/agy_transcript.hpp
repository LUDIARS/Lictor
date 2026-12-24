// Domain: transcript-observation
#pragma once
// src/agy-transcript.ts — agy (SQLite-backed) transcript relay.
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/transcript_sink.hpp"
#include "lictor/transcript_tail.hpp"

namespace lictor {

struct AgyTranscriptOptions {
    std::shared_ptr<AgyLaunch> launch;
    std::string cwd;
    // Blocking (await); may throw.
    std::function<void(const TranscriptFrameInput& frame)> send;
    std::function<void()> on_user_message;
    std::function<bool()> is_session_active;
    std::function<void(const std::string& message)> warn;
    std::optional<std::string> root;
    std::optional<int> poll_ms;
};

TranscriptTailHandle start_agy_transcript(AgyTranscriptOptions opts);

}  // namespace lictor
