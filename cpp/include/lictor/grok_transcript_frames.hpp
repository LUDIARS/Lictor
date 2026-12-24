// Domain: transcript-observation
#pragma once
// src/grok-transcript-frames.ts — one Grok session/update -> frames.
#include <vector>

#include "lictor/jsutil.hpp"
#include "lictor/transcript_tail.hpp"

namespace lictor {

// Augur contract-wrap C-17 (observe), src/grok-transcript-frames.ts:13.
// params: the JSON-RPC params (Json null for undefined).
std::vector<Frame> grok_update_to_frames(const Json& params, const PreviewJson& preview_json);

}  // namespace lictor
