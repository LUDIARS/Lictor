// Domain: transcript-observation
// src/grok-transcript-frames.ts
#include "lictor/grok_transcript_frames.hpp"

#include <span>

#include "lictor/contracts/contract_runtime.hpp"

namespace lictor {

namespace {

const Json* prop(const Json* obj, std::string_view key) {
    if (!obj || !obj->is_object()) return nullptr;
    return obj->find(key);
}
bool is_str(const Json* v) { return v && v->is_string(); }
bool str_eq(const Json* v, std::string_view s) { return is_str(v) && v->as_string() == s; }
const Json& or_null(const Json* v) {
    static const Json null_value;
    return v ? *v : null_value;
}

std::vector<Frame> grok_update_to_frames_impl(const Json& params, const PreviewJson& preview_json) {
    const Json* update = prop(&params, "update");
    const Json* text = prop(prop(update, "content"), "text");
    const Json* event = prop(update, "sessionUpdate");
    const std::string ev = is_str(event) ? event->as_string() : "";
    if (!is_str(event)) return {};
    if (ev == "agent_message_chunk" || ev == "user_message_chunk") {
        if (!is_str(text)) return {};
        Json payload = Json::object();
        payload.set("role", ev == "user_message_chunk" ? "user" : "assistant");
        payload.set("text", text->as_string());
        return {Frame{"text", std::move(payload)}};
    }
    if (ev == "agent_thought_chunk") {
        if (!is_str(text)) return {};
        Json payload = Json::object();
        payload.set("role", "assistant");
        payload.set("preview", str::slice_units(text->as_string(), 400));
        return {Frame{"thinking", std::move(payload)}};
    }
    if (ev == "tool_call") {
        const Json* id = prop(update, "toolCallId");
        if (!is_str(id)) return {};
        const Json* name = prop(prop(prop(update, "_meta"), "x.ai/tool"), "name");
        const Json* title = prop(update, "title");
        Json payload = Json::object();
        payload.set("role", "assistant");
        payload.set("name", is_str(name) ? name->as_string() : is_str(title) ? title->as_string() : std::string("unknown"));
        payload.set("tool_use_id", id->as_string());
        payload.set("input_preview", preview_json(or_null(prop(update, "rawInput"))));
        return {Frame{"tool-use", std::move(payload)}};
    }
    if (ev == "tool_call_update") {
        const Json* id = prop(update, "toolCallId");
        const Json* status = prop(update, "status");
        if (!is_str(id) || !is_str(status) || status->as_string().empty() || status->as_string() == "pending" ||
            status->as_string() == "in_progress")
            return {};
        std::vector<std::string> texts;
        const Json* content = prop(update, "content");
        if (content && content->is_array()) {
            for (const Json& item : content->items()) {
                const Json* t = prop(prop(&item, "content"), "text");
                if (str_eq(prop(&item, "type"), "content") && is_str(t)) texts.push_back(t->as_string());
            }
        }
        Json payload = Json::object();
        payload.set("tool_use_id", id->as_string());
        payload.set("is_error", status->as_string() != "completed");
        payload.set("preview", preview_json(Json(str::join(texts, "\n"))));
        return {Frame{"tool-result", std::move(payload)}};
    }
    return {};
}

// src/contracts/grok-transcript-frames.contract.ts
contract::Verdict post_check(std::span<const Frame> result, const Json& params) {
    const Json* update = prop(&params, "update");
    const Json* text = prop(prop(update, "content"), "text");
    const Frame* frame = result.empty() ? nullptr : &result[0];
    const Json* payload = frame ? &frame->payload : nullptr;
    auto pf = [&](std::string_view k) { return prop(payload, k); };
    if (result.size() > 1) return "one Grok update emitted multiple frames";
    const Json* event = prop(update, "sessionUpdate");
    const std::string ev = is_str(event) ? event->as_string() : "";
    if (is_str(event)) {
        if (ev == "user_message_chunk" || ev == "agent_message_chunk") {
            if (is_str(text)) {
                const char* role = ev == "user_message_chunk" ? "user" : "assistant";
                if (frame && frame->kind == "text" && str_eq(pf("role"), role) && str_eq(pf("text"), text->as_string()))
                    return std::nullopt;
                return "Grok message or role was changed";
            }
        } else if (ev == "agent_thought_chunk") {
            if (is_str(text)) {
                if (frame && frame->kind == "thinking" && str_eq(pf("role"), "assistant") &&
                    str_eq(pf("preview"), str::slice_units(text->as_string(), 400)))
                    return std::nullopt;
                return "Grok thinking preview differs from its source";
            }
        } else if (ev == "tool_call") {
            const Json* id = prop(update, "toolCallId");
            if (is_str(id)) {
                if (frame && frame->kind == "tool-use" && str_eq(pf("role"), "assistant") &&
                    str_eq(pf("tool_use_id"), id->as_string()) && is_str(pf("name")) && is_str(pf("input_preview")))
                    return std::nullopt;
                return "Grok tool call lost its identity or preview";
            }
        } else if (ev == "tool_call_update") {
            const Json* id = prop(update, "toolCallId");
            const Json* status = prop(update, "status");
            if (is_str(id) && is_str(status) && !status->as_string().empty() && status->as_string() != "pending" &&
                status->as_string() != "in_progress") {
                const Json* is_error = pf("is_error");
                if (frame && frame->kind == "tool-result" && str_eq(pf("tool_use_id"), id->as_string()) && is_error &&
                    is_error->is_bool() && is_error->as_bool() == (status->as_string() != "completed") &&
                    is_str(pf("preview")))
                    return std::nullopt;
                return "Grok terminal tool status was not preserved";
            }
        }
    }
    if (result.empty()) return std::nullopt;
    return "Grok control or incomplete update emitted a frame";
}

}  // namespace

std::vector<Frame> grok_update_to_frames(const Json& params, const PreviewJson& preview_json) {
    return contract::observe<std::vector<Frame>>(
        {"C-17", "f6a5d608", "src/grok-transcript-frames.ts:13"}, {},
        [&] { return grok_update_to_frames_impl(params, preview_json); },
        [&](const std::vector<Frame>& result) { return post_check(result, params); });
}

}  // namespace lictor
