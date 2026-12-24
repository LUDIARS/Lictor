// Domain: transcript-observation
// src/grok-turn-frames.ts
#include "lictor/grok_turn_frames.hpp"

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/grok_transcript_frames.hpp"

namespace lictor {

namespace {

const Json* prop(const Json* obj, std::string_view key) {
    if (!obj || !obj->is_object()) return nullptr;
    return obj->find(key);
}
bool is_str(const Json* v) { return v && v->is_string(); }
bool str_eq(const Json* v, std::string_view s) { return is_str(v) && v->as_string() == s; }

Frame assistant_text(const std::string& text, const std::optional<std::string>& phase = std::nullopt) {
    Json payload = Json::object();
    payload.set("role", "assistant");
    payload.set("text", text);
    if (phase) payload.set("phase", *phase);
    return Frame{"text", std::move(payload)};
}

GrokTurnUpdate decode_impl(const std::optional<std::string>& pending, const Json& params, const PreviewJson& preview_json) {
    const Json* update = prop(&params, "update");
    const Json* event = prop(update, "sessionUpdate");
    const std::string ev = is_str(event) ? event->as_string() : "";
    if (is_str(event)) {
        if (ev == "agent_message_chunk") {
            const Json* text = prop(prop(update, "content"), "text");
            if (is_str(text)) return {pending.value_or("") + text->as_string(), {}};
            return {pending, {}};
        }
        if (ev == "turn_completed") {
            const std::string phase = str_eq(prop(update, "stop_reason"), "end_turn") ? "final_answer" : "commentary";
            if (!pending) return {std::nullopt, {}};
            return {std::nullopt, {assistant_text(*pending, phase)}};
        }
        if (ev == "tool_call" || ev == "tool_call_update" || ev == "user_message_chunk" || ev == "agent_thought_chunk") {
            auto frames = grok_update_to_frames(params, preview_json);
            if (pending) frames.insert(frames.begin(), assistant_text(*pending, "commentary"));
            return {std::nullopt, std::move(frames)};
        }
    }
    return {pending, {}};
}

// src/contracts/grok-turn-frames.contract.ts
contract::Verdict post_check(const GrokTurnUpdate& result, const std::optional<std::string>& pending, const Json& params) {
    const Json* update = prop(&params, "update");
    const Json* event = prop(update, "sessionUpdate");
    const std::string ev = is_str(event) ? event->as_string() : "";
    const Json* text = prop(prop(update, "content"), "text");
    if (is_str(event) && ev == "agent_message_chunk") {
        const std::optional<std::string> expected =
            is_str(text) ? std::optional<std::string>(pending.value_or("") + text->as_string()) : pending;
        if (result.pending == expected && result.frames.empty()) return std::nullopt;
        return "assistant chunks must accumulate without emitting";
    }
    const bool boundary = is_str(event) && (ev == "turn_completed" || ev == "tool_call" || ev == "tool_call_update" ||
                                            ev == "user_message_chunk" || ev == "agent_thought_chunk");
    if (!boundary) {
        if (result.pending == pending && result.frames.empty()) return std::nullopt;
        return "control updates must preserve pending text";
    }
    if (result.pending) return "a boundary must clear pending text";
    std::vector<std::size_t> assistant_texts;
    for (std::size_t i = 0; i < result.frames.size(); ++i) {
        const Frame& f = result.frames[i];
        if (f.kind == "text" && str_eq(prop(&f.payload, "role"), "assistant")) assistant_texts.push_back(i);
    }
    if (!pending) {
        if (assistant_texts.empty()) return std::nullopt;
        return "emitted assistant text without a chunk";
    }
    const std::string expected_phase =
        ev == "turn_completed" && str_eq(prop(update, "stop_reason"), "end_turn") ? "final_answer" : "commentary";
    const Json* payload = assistant_texts.empty() ? nullptr : &result.frames[assistant_texts[0]].payload;
    if (assistant_texts.size() == 1 && assistant_texts[0] == 0 && str_eq(prop(payload, "text"), *pending) &&
        str_eq(prop(payload, "phase"), expected_phase) && (ev != "turn_completed" || result.frames.size() == 1))
        return std::nullopt;
    return "pending text must be emitted first with the phase selected by the boundary";
}

}  // namespace

/** @implements SPEC-GROK-TRANSCRIPT-PHASE */
GrokTurnUpdate decode_grok_turn_update(const std::optional<std::string>& pending, const Json& params,
                                       const PreviewJson& preview_json) {
    return contract::observe<GrokTurnUpdate>(
        {"C-19", "af0d3688", "src/grok-turn-frames.ts:13"}, {},
        [&] { return decode_impl(pending, params, preview_json); },
        [&](const GrokTurnUpdate& result) { return post_check(result, pending, params); });
}

std::vector<Frame> GrokFrameDecoder::consume(const std::string& line) {
    const auto message = js::parse(line);
    if (!message) return {};  // A malformed JSONL record provides no turn boundary.
    const Json* method = prop(&*message, "method");
    if (!str_eq(method, "session/update") && !str_eq(method, "_x.ai/session/update")) return {};
    const Json* params = prop(&*message, "params");
    const Json null_value;
    auto next = decode_grok_turn_update(pending_, params ? *params : null_value, preview_json_);
    pending_ = std::move(next.pending);
    return std::move(next.frames);
}

std::vector<Frame> GrokFrameDecoder::flush() {
    std::vector<Frame> frames;
    if (pending_) frames.push_back(assistant_text(*pending_));
    pending_.reset();
    return frames;
}

}  // namespace lictor
