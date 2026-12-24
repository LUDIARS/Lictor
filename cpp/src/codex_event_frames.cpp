// Domain: codex-runtime-bridge
// src/codex-event-frames.ts
#include "lictor/codex_event_frames.hpp"

#include <algorithm>
#include <vector>

#include "lictor/text.hpp"

namespace lictor {

namespace {

// ParamsSchema.safeParse(params): true when the shape is accepted.
bool valid_params(const Json& p) {
    if (!p.is_object()) return false;
    if (const Json* v = p.find("threadId"); v && !v->is_string()) return false;
    if (const Json* v = p.find("turnId"); v && !v->is_string()) return false;
    if (const Json* turn = p.find("turn")) {
        if (!turn->is_object()) return false;
        const Json* id = turn->find("id");
        if (!id || !id->is_string()) return false;
        if (const Json* status = turn->find("status"); status && !status->is_string()) return false;
    }
    if (const Json* item = p.find("item")) {
        if (!item->is_object()) return false;
        const Json* id = item->find("id");
        const Json* type = item->find("type");
        if (!id || !id->is_string() || !type || !type->is_string()) return false;
    }
    if (const Json* error = p.find("error")) {
        if (!error->is_object()) return false;
        const Json* message = error->find("message");
        if (!message || !message->is_string()) return false;
    }
    return true;
}

std::optional<std::string> opt_string(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    return v && v->is_string() ? std::optional<std::string>(v->as_string()) : std::nullopt;
}

// x ?? null for an optional string
Json or_null(const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); }

Json string_or_null(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    return v && v->is_string() ? *v : Json(nullptr);
}
Json number_or_null(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    return v && v->is_number() ? *v : Json(nullptr);
}

bool js_blank(const std::string& s) { return js_trim_utf8(s).empty(); }

std::optional<std::string> extract_user_message_text(const Json* content) {
    if (!content || !content->is_array()) return std::nullopt;
    std::vector<std::string> texts;
    for (const Json& entry : content->items()) {
        if (!entry.is_object() && !entry.is_array()) continue;
        const Json* type = entry.find("type");
        const Json* text = entry.find("text");
        if (type && type->is_string() && type->as_string() == "text" && text && text->is_string() &&
            !js_blank(text->as_string()))
            texts.push_back(text->as_string());
    }
    return texts.empty() ? std::nullopt : std::optional<std::string>(str::join(texts, "\n"));
}

std::optional<std::string> extract_reasoning_summary(const Json& item) {
    for (const char* key : {"summary", "text"}) {
        const Json* candidate = item.find(key);
        if (!candidate) continue;
        if (candidate->is_string() && !js_blank(candidate->as_string())) return candidate->as_string();
        if (candidate->is_array()) {
            std::vector<std::string> parts;
            for (const Json& v : candidate->items())
                if (v.is_string()) parts.push_back(v.as_string());
            const std::string text = str::join(parts, "\n");
            if (!js_blank(text)) return text;
        }
    }
    return std::nullopt;
}

Json extract_file_changes(const Json* changes) {
    Json safe = Json::array();
    if (!changes || !changes->is_array()) return safe;
    for (const Json& change : changes->items()) {
        if (!change.is_object()) continue;
        const Json* path = change.find("path");
        if (!path || !path->is_string()) continue;
        safe.push_back(Json::object({{"path", *path}, {"kind", string_or_null(change, "kind")}}));
    }
    return safe;
}

std::optional<std::string> extract_error_message(const Json* error) {
    if (!error || !(error->is_object() || error->is_array())) return std::nullopt;
    const Json* message = error->find("message");
    return message && message->is_string() ? std::optional<std::string>(str::slice_units(message->as_string(), 2'000))
                                           : std::nullopt;
}

Json safe_error_code(const Json* info) {
    if (!info) return nullptr;
    if (info->is_string()) return *info;
    if (info->is_object()) return info->members().size() == 1 ? Json(info->members()[0].first) : Json(nullptr);
    if (info->is_array()) return info->items().size() == 1 ? Json("0") : Json(nullptr);
    return nullptr;
}

bool is_safe_unknown_key(const std::string& key) {
    const std::string lower = str::to_lower_ascii(key);
    for (const char* bad : {"token", "authorization", "secret", "password", "argument", "content", "output", "diff"})
        if (lower.find(bad) != std::string::npos) return false;
    return true;
}

std::optional<CodexMappedFrame> frame(std::string dedup_key, std::string kind, Json payload) {
    CodexMappedFrame f;
    f.dedup_key = std::move(dedup_key);
    f.kind = std::move(kind);
    f.payload = std::move(payload);
    return f;
}

std::optional<CodexMappedFrame> map_notification(const std::string& method, const Json& params) {
    const std::string thread_id = params.at("threadId").as_string();
    const auto turn_id = opt_string(params, "turnId");
    const Json* turn = params.find("turn");
    if ((method == "turn/started" || method == "turn/completed") && turn) {
        const std::string tid = turn->at("id").as_string();
        return frame(thread_id + ":" + tid + ":" + method, "raw",
                     Json::object({{"type", method == "turn/started" ? "codex_turn_started" : "codex_turn_completed"},
                                   {"thread_id", thread_id},
                                   {"turn_id", tid},
                                   {"status", string_or_null(*turn, "status")},
                                   {"error", or_null(extract_error_message(turn->find("error")))}}));
    }
    const Json* error = params.find("error");
    if (method == "error" && error) {
        const std::string message = error->at("message").as_string();
        return frame(thread_id + ":" + turn_id.value_or("none") + ":error:" + message, "raw",
                     Json::object({{"type", "codex_error"},
                                   {"thread_id", thread_id},
                                   {"turn_id", or_null(turn_id)},
                                   {"message", str::slice_units(message, 2'000)},
                                   {"code", safe_error_code(error->find("codexErrorInfo"))}}));
    }
    const Json* item_p = params.find("item");
    if (method != "item/completed" || !item_p) return std::nullopt;

    const Json& item = *item_p;
    const std::string item_id = item.at("id").as_string();
    const std::string type = item.at("type").as_string();
    const std::string base_key = thread_id + ":" + turn_id.value_or("none") + ":" + item_id + ":completed";
    if (type == "userMessage") {
        const auto text = extract_user_message_text(item.find("content"));
        if (!text) return std::nullopt;
        return frame(base_key, "text",
                     Json::object({{"role", "user"}, {"text", *text}, {"item_id", item_id}, {"turn_id", or_null(turn_id)}}));
    }
    if (type == "agentMessage") {
        const Json* text = item.find("text");
        if (!text || !text->is_string() || js_blank(text->as_string())) return std::nullopt;
        return frame(base_key, "text",
                     Json::object({{"role", "assistant"},
                                   {"text", *text},
                                   {"phase", string_or_null(item, "phase")},
                                   {"item_id", item_id},
                                   {"turn_id", or_null(turn_id)}}));
    }
    if (type == "reasoning") {
        const auto summary = extract_reasoning_summary(item);
        if (!summary) return std::nullopt;
        return frame(base_key, "thinking",
                     Json::object({{"text", *summary}, {"item_id", item_id}, {"turn_id", or_null(turn_id)}}));
    }
    if (type == "commandExecution") {
        return frame(base_key, "tool",
                     Json::object({{"type", "command_execution"},
                                   {"item_id", item_id},
                                   {"turn_id", or_null(turn_id)},
                                   {"command", string_or_null(item, "command")},
                                   {"cwd", string_or_null(item, "cwd")},
                                   {"status", string_or_null(item, "status")},
                                   {"exit_code", number_or_null(item, "exitCode")},
                                   {"duration_ms", number_or_null(item, "durationMs")}}));
    }
    if (type == "fileChange") {
        return frame(base_key, "tool",
                     Json::object({{"type", "file_change"},
                                   {"item_id", item_id},
                                   {"turn_id", or_null(turn_id)},
                                   {"status", string_or_null(item, "status")},
                                   {"changes", extract_file_changes(item.find("changes"))}}));
    }
    if (type == "mcpToolCall") {
        return frame(base_key, "tool",
                     Json::object({{"type", "mcp_tool_call"},
                                   {"item_id", item_id},
                                   {"turn_id", or_null(turn_id)},
                                   {"server", string_or_null(item, "server")},
                                   {"tool", string_or_null(item, "tool")},
                                   {"status", string_or_null(item, "status")},
                                   {"error", or_null(extract_error_message(item.find("error")))}}));
    }
    std::vector<std::string> keys;
    for (const auto& [key, value] : item.members())
        if (is_safe_unknown_key(key)) keys.push_back(key);
    std::sort(keys.begin(), keys.end());
    Json key_array = Json::array();
    for (auto& k : keys) key_array.push_back(std::move(k));
    return frame(base_key, "raw",
                 Json::object({{"type", "codex_item_completed"},
                               {"item_type", type},
                               {"item_id", item_id},
                               {"turn_id", or_null(turn_id)},
                               {"keys", key_array}}));
}

}  // namespace

std::optional<std::string> notification_thread_id(const CodexRpcNotification& notification) {
    if (!valid_params(notification.params)) return std::nullopt;
    return opt_string(notification.params, "threadId");
}

std::optional<CodexMappedFrame> CodexEventFrameMapper::map(const CodexRpcNotification& notification) {
    if (!valid_params(notification.params)) return std::nullopt;
    const Json& params = notification.params;
    if (opt_string(params, "threadId") != expected_thread_id_) return std::nullopt;

    auto mapped = map_notification(notification.method, params);
    if (!mapped || seen_.contains(mapped->dedup_key)) return std::nullopt;
    seen_.insert(mapped->dedup_key);
    return mapped;
}

std::optional<CodexTurnCompletion> parse_turn_completion(const CodexRpcNotification& notification,
                                                         const std::string& expected_thread_id) {
    if (notification.method != "turn/completed") return std::nullopt;
    const Json& params = notification.params;
    if (!valid_params(params) || opt_string(params, "threadId") != expected_thread_id || !params.find("turn"))
        return std::nullopt;
    const Json& turn = params.at("turn");
    return CodexTurnCompletion{expected_thread_id, turn.at("id").as_string(),
                               opt_string(turn, "status").value_or("unknown"),
                               extract_error_message(turn.find("error"))};
}

}  // namespace lictor
