// Domain: codex-runtime-bridge
#pragma once
// src/codex-transcript-successor.ts
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

struct CodexTranscriptCandidate {
    std::string path;
    std::optional<std::string> first_line;
};

struct OwnedCodexConversation {
    std::string path;
    std::string session_id;
    double started_at = 0;
};

// A later top-level conversation belonging to this exact Lictor wrapper.
std::optional<OwnedCodexConversation> find_codex_transcript_successor(
    const CodexTranscriptCandidate& current, std::span<const CodexTranscriptCandidate> candidates,
    const std::string& owner, const std::optional<std::string>& expected_originator);

}  // namespace lictor
