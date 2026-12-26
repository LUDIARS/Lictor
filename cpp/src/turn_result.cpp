// Domain: transcript-observation
#include "lictor/turn_result.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

// @implements spec/interface/session-launch.md
namespace lictor {

namespace {
constexpr std::size_t kMaxSummaryChars = 4000;

const Json* member(const Json* value, const char* key) { return value && value->is_object() ? value->find(key) : nullptr; }

std::string text_of(const Json* value) { return value && value->is_string() ? value->as_string() : std::string(); }

std::int64_t count_of(const Json* value) {
    constexpr double kMax = 1e15;
    const double n = value && value->is_number() ? value->as_number() : 0;
    return std::isfinite(n) && n > 0 ? static_cast<std::int64_t>(std::min(n, kMax)) : 0;
}

// The text parts of a claude message, joined.
std::string spoken(const Json* content) {
    if (!content || !content->is_array()) return text_of(content);
    std::string out;
    for (const Json& part : content->items()) {
        if (text_of(member(&part, "type")) != "text") continue;
        if (!out.empty()) out += "\n";
        out += text_of(member(&part, "text"));
    }
    return out;
}
}  // namespace

std::optional<TurnResult> TurnWatcher::end(bool succeeded, const std::string& text) {
    ended_ = true;
    so_far_.succeeded = succeeded;
    so_far_.summary = str::slice_units(text, kMaxSummaryChars);
    return so_far_;
}

std::optional<TurnResult> TurnWatcher::claude(const Json& entry) {
    const Json* side = entry.find("isSidechain");
    if (side && side->is_bool() && side->as_bool()) return std::nullopt;  // a sub-agent's turn
    const Json* message = entry.find("message");
    if (const Json* usage = member(message, "usage")) {
        const std::string id = text_of(member(message, "id"));
        const std::int64_t input = count_of(member(usage, "input_tokens")) + count_of(member(usage, "cache_creation_input_tokens")) +
                                   count_of(member(usage, "cache_read_input_tokens"));
        const std::int64_t output = count_of(member(usage, "output_tokens"));
        if (id.empty() || id != counted_message_) counted_input_ = counted_output_ = 0;
        so_far_.input_tokens += std::max<std::int64_t>(0, input - counted_input_);
        so_far_.output_tokens += std::max<std::int64_t>(0, output - counted_output_);
        counted_message_ = id;
        counted_input_ = std::max(counted_input_, input);
        counted_output_ = std::max(counted_output_, output);
    }
    const std::string text = spoken(member(message, "content"));
    const Json* failed = entry.find("isApiErrorMessage");
    if (failed && failed->is_bool() && failed->as_bool()) return end(false, text);
    const std::string stop = text_of(member(message, "stop_reason"));
    if (stop == "refusal") return end(false, text);
    // The same message can also have a line without text, before the one that says it.
    if ((stop == "end_turn" || stop == "stop_sequence") && !text.empty()) return end(true, text);
    return std::nullopt;
}

std::optional<TurnResult> TurnWatcher::codex(const Json& payload) {
    const std::string type = text_of(payload.find("type"));
    if (type == "token_count") {
        if (const Json* total = member(member(&payload, "info"), "total_token_usage")) {
            so_far_.input_tokens = count_of(member(total, "input_tokens"));
            so_far_.output_tokens = count_of(member(total, "output_tokens"));
        }
        return std::nullopt;
    }
    if (type == "agent_message") so_far_.summary = text_of(payload.find("message"));
    if (type == "task_complete") {
        const std::string last = text_of(payload.find("last_agent_message"));
        return end(true, last.empty() ? std::string(so_far_.summary) : last);
    }
    if (type == "turn_aborted") return end(false, std::string(so_far_.summary));
    return std::nullopt;
}

std::optional<TurnResult> TurnWatcher::consume(const std::string& line) {
    if (ended_) return std::nullopt;
    const auto entry = js::parse(line);
    if (!entry || !entry->is_object()) return std::nullopt;
    const std::string type = text_of(entry->find("type"));
    if (type == "assistant") return claude(*entry);
    const Json* payload = entry->find("payload");
    if (type == "event_msg" && payload && payload->is_object()) return codex(*payload);
    return std::nullopt;
}

}  // namespace lictor
