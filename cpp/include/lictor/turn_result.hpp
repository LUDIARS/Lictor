// Domain: transcript-observation
#pragma once
// The end of the first turn, read from the provider's own transcript (claude, codex).
#include <cstdint>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

struct TurnResult {
    bool succeeded = false;
    std::string summary;  // what the AI said last; its own words, not an instruction
    // Tokens of the turn. The input includes what the provider read from its cache.
    std::int64_t input_tokens = 0;
    std::int64_t output_tokens = 0;
};

class TurnWatcher {
public:
    // One transcript line. The result, once, with the line that ends the turn.
    std::optional<TurnResult> consume(const std::string& line);

private:
    std::optional<TurnResult> claude(const Json& entry);
    std::optional<TurnResult> codex(const Json& payload);
    std::optional<TurnResult> end(bool succeeded, const std::string& text);

    TurnResult so_far_;
    std::string counted_message_;  // claude repeats a message's usage on each of its lines
    std::int64_t counted_input_ = 0;
    std::int64_t counted_output_ = 0;
    bool ended_ = false;
};

}  // namespace lictor
