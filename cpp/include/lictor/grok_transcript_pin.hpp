// Domain: transcript-observation
#pragma once
// src/grok-transcript-pin.ts
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/process.hpp"
#include "lictor/provider.hpp"

namespace lictor {

struct GrokTranscriptPin {
    std::vector<std::string> args;
    std::string path;
};

// Augur contract-wrap C-16 (observe), src/grok-transcript-pin.ts:8.
std::optional<GrokTranscriptPin> resolve_grok_transcript_pin(const ProviderConfig& provider,
                                                             std::span<const std::string> args,
                                                             const std::string& cwd, const proc::Env& env,
                                                             const std::function<std::string()>& create_uuid);

}  // namespace lictor
