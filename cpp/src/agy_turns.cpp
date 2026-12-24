// Domain: transcript-observation
// src/agy-turns.ts
#include "lictor/agy_turns.hpp"

#include <algorithm>

#include "lictor/contracts/contract_runtime.hpp"

namespace lictor {

namespace {

constexpr std::int64_t kPublishedSettleMs = 2'000;

bool has_text(const std::optional<std::string>& text) { return text && !text->empty(); }

std::optional<std::string> select_raw(const AgyAssistantStep& step, std::optional<int> later, bool idle) {
    if (step.status != AGY_DONE || !has_text(step.text)) return std::nullopt;
    if (step.has_tool_calls || later == AGY_ASSISTANT || later == AGY_TOOL) return "commentary";
    return later == AGY_USER || idle ? std::optional<std::string>("final_answer") : std::nullopt;
}

}  // namespace

std::optional<std::string> select_agy_assistant_phase(const AgyAssistantStep& step, std::optional<int> later,
                                                      bool idle) {
    using R = std::optional<std::string>;
    return contract::observe<R>(
        {"C-11", "7cc804d3", "src/agy-turns.ts:9"}, {}, [&] { return select_raw(step, later, idle); },
        [&](const R& result) -> contract::Verdict {
            // src/contracts/agy-turn.contract.ts
            const bool eligible = step.status == 3 && has_text(step.text) && !step.has_tool_calls &&
                                  (later == 14 || (!later && idle));
            const bool final_answer = result == "final_answer";
            if (eligible && final_answer) return std::nullopt;
            if (eligible || final_answer) return "agy final answer boundary mismatch";
            return std::nullopt;
        });
}

// agy may mark the tail response row with a non-pending status other than done
// before its text arrives, or as done without text. While no later row exists
// the text is still being written: re-read the same row from the next SQLite
// snapshot. With a later row it really is empty (an empty commentary before a
// tool call ...) and can be skipped.
bool is_unsettled_tail(const AgyAssistantStep& step, const AgyRow* next) {
    return next == nullptr && !step.has_tool_calls && !(step.status == AGY_DONE && has_text(step.text));
}

std::vector<TranscriptFrameInput> AgyTurns::consume(const std::vector<AgyRow>& rows, std::size_t limit,
                                                    std::int64_t now, std::optional<std::int64_t> terminal_done_at,
                                                    bool allow_storage_idle) {
    std::vector<TranscriptFrameInput> frames;
    std::ptrdiff_t last_prompt_index = -1;
    for (std::ptrdiff_t index = static_cast<std::ptrdiff_t>(rows.size()) - 1; index >= 0; --index) {
        if (rows[index].step_type != AGY_USER || rows[index].status != AGY_DONE) continue;
        last_prompt_index = index;
        break;
    }
    const std::size_t n = std::min(limit, rows.size());
    for (std::size_t index = 0; index < n; ++index) {
        const AgyRow& row = rows[index];
        const AgyRow* next = index + 1 < rows.size() ? &rows[index + 1] : nullptr;
        const bool pending = row.status == 0 || row.status == 1 || row.status == 2;
        if (pending && static_cast<std::ptrdiff_t>(index) >= last_prompt_index) break;
        const std::int64_t previous = cursor;
        cursor = row.idx;
        if (pending) continue;

        if (row.step_type == AGY_USER) prompt_at_ = std::nullopt;
        const AgyStep step = decode_agy_step(row);
        if (step.kind == AgyStep::Kind::User && row.status == AGY_DONE && step.timestamp &&
            *step.timestamp >= spawned_at_) {
            prompt_at_ = step.timestamp;
            frames.push_back({"text", Json::object({{"role", "user"}, {"text", *step.text}})});
        } else if (prompt_at_ && step.kind == AgyStep::Kind::Tool &&
                   (row.status == AGY_DONE || row.status == 6 || row.status == 7)) {
            frames.push_back({"tool-use", Json::object({{"role", "assistant"},
                                                        {"name", step.name},
                                                        {"tool_use_id", step.id}})});
        } else if (prompt_at_ && step.kind == AgyStep::Kind::Assistant && is_unsettled_tail(step.assistant(), next)) {
            // Text not yet written: re-read this row from the next SQLite snapshot.
            cursor = previous;
            break;
        } else if (prompt_at_ && step.kind == AgyStep::Kind::Assistant && has_text(step.text) &&
                   row.status == AGY_DONE) {
            const std::optional<int> later = next ? std::optional<int>(next->step_type) : std::nullopt;
            const bool idle =
                (!later || *later == 0) && is_idle(step.assistant(), *step.text, now, terminal_done_at, allow_storage_idle);
            const auto phase = select_agy_assistant_phase(step.assistant(), later, idle);
            if (!phase) {
                // Re-read the candidate with its successors from the next SQLite snapshot.
                cursor = previous;
                break;
            }
            final_candidate_ = std::nullopt;
            if (*phase == "final_answer") prompt_at_ = std::nullopt;
            frames.push_back(
                {"text", Json::object({{"role", "assistant"}, {"text", *step.text}, {"phase", *phase}})});
        }
    }
    return frames;
}

bool AgyTurns::is_idle(const AgyAssistantStep& step, const std::string& text, std::int64_t now,
                       std::optional<std::int64_t> terminal_done_at, bool allow_storage_idle) {
    if (terminal_done_at && prompt_at_ && *terminal_done_at >= *prompt_at_) return true;
    // Some terminal transports discard custom OSC. In the observed SQLite format,
    // field 8 is the published response, while field 1 is the raw response. An
    // unchanged published tail without queued tools is also a completion signal.
    if (!allow_storage_idle || !step.published || step.has_tool_calls) return false;
    if (!final_candidate_ || final_candidate_->idx != step.idx || final_candidate_->text != text) {
        final_candidate_ = FinalCandidate{step.idx, text, now};
        return false;
    }
    return now - final_candidate_->since >= kPublishedSettleMs;
}

}  // namespace lictor
