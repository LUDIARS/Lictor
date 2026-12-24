// Domain: transcript-observation
#pragma once
// src/agy-turns.ts — turn agy SQLite rows into transcript frames.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/agy_steps.hpp"
#include "lictor/transcript_sink.hpp"

namespace lictor {

// "commentary" | "final_answer"; nullopt = not decided yet.
// contract C-11 (observe), src/agy-turns.ts:9. later: the next row's step_type.
std::optional<std::string> select_agy_assistant_phase(const AgyAssistantStep& step, std::optional<int> later,
                                                      bool idle);

// next: the following row, nullptr when this is the tail.
bool is_unsettled_tail(const AgyAssistantStep& step, const AgyRow* next);

class AgyTurns {
public:
    explicit AgyTurns(std::int64_t spawned_at) : spawned_at_(spawned_at) {}

    std::int64_t cursor = -1;

    std::vector<TranscriptFrameInput> consume(std::span<const AgyRow> rows, std::size_t limit, std::int64_t now,
                                              std::optional<std::int64_t> terminal_done_at,
                                              bool allow_storage_idle = true);

private:
    bool is_idle(const AgyAssistantStep& step, const std::string& text, std::int64_t now,
                 std::optional<std::int64_t> terminal_done_at, bool allow_storage_idle);

    struct FinalCandidate {
        std::int64_t idx;
        std::string text;
        std::int64_t since;
    };
    std::int64_t spawned_at_;
    std::optional<std::int64_t> prompt_at_;
    std::optional<FinalCandidate> final_candidate_;
};

}  // namespace lictor
