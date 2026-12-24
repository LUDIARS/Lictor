// Domain: transcript-observation
#pragma once
// src/grok-turn-frames.ts — accumulate Grok assistant chunks into turn-phase text frames.
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/transcript_tail.hpp"

namespace lictor {

struct GrokTurnUpdate {
    std::optional<std::string> pending;
    std::vector<Frame> frames;
};

// Augur contract-wrap C-19 (observe), src/grok-turn-frames.ts:13.
GrokTurnUpdate decode_grok_turn_update(const std::optional<std::string>& pending, const Json& params,
                                       const PreviewJson& preview_json);

class GrokFrameDecoder {
public:
    explicit GrokFrameDecoder(PreviewJson preview_json) : preview_json_(std::move(preview_json)) {}
    std::vector<Frame> consume(const std::string& line);
    void reset() { pending_.reset(); }
    std::vector<Frame> flush();

private:
    PreviewJson preview_json_;
    std::optional<std::string> pending_;
};

}  // namespace lictor
