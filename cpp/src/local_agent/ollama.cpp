// Domain: local-agent
// src/local-agent/ollama.ts
#include "lictor/local_agent/ollama.hpp"

#include <stdexcept>

#include "lictor/http.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor::local_agent {

namespace {

http::Response post(const std::vector<ChatMessage>& messages, const OllamaClientOptions& opts, bool stream) {
    http::Request req;
    req.method = "POST";
    req.body = js::stringify(Json::object({{"model", opts.model},
                                           {"messages", chat_messages_json(messages)},
                                           {"max_tokens", opts.max_tokens},
                                           {"stream", stream}}));
    if (!opts.api_key.empty()) req.headers.emplace_back("authorization", "Bearer " + opts.api_key);
    // setTimeout(() => controller.abort(), timeoutMs)
    req.timeout_ms = opts.timeout_ms >= 1 ? static_cast<int>(std::min(opts.timeout_ms, 2147483647.0)) : 1;
    const auto started = rt::now_ms();
    try {
        return http::request(opts.base_url + "/chat/completions", req);
    } catch (const http::NetworkError&) {
        // fetch() rejects with AbortError on the timer, TypeError otherwise.
        if (static_cast<double>(rt::now_ms() - started) >= opts.timeout_ms) {
            throw std::runtime_error("This operation was aborted");
        }
        throw std::runtime_error("fetch failed");
    }
}

[[noreturn]] void throw_http(const http::Response& res) {
    const std::string body = encode_utf8(decode_utf8_lossy(res.body));
    throw std::runtime_error("local LLM http " + std::to_string(res.status) + ": " + str::slice_units(body, 200));
}

}  // namespace

Json chat_messages_json(const std::vector<ChatMessage>& messages) {
    Json arr = Json::array();
    for (const auto& m : messages) arr.push_back(Json::object({{"role", m.role}, {"content", m.content}}));
    return arr;
}

std::string chat_stream(const std::vector<ChatMessage>& messages, const OllamaClientOptions& opts,
                        const std::function<void(const std::string&)>& on_token) {
    const http::Response res = post(messages, opts, true);
    if (!res.ok()) throw_http(res);
    // Whole body at once (no streaming fetch in Portus); same SSE line handling.
    std::string buf = encode_utf8(decode_utf8_lossy(res.body));
    std::string full;
    std::size_t nl;
    while ((nl = buf.find('\n')) != std::string::npos) {
        const std::string line = str::trim(std::string_view(buf).substr(0, nl));
        buf.erase(0, nl + 1);
        if (!line.starts_with("data:")) continue;
        const std::string payload = str::trim(std::string_view(line).substr(5));
        if (payload == "[DONE]") continue;
        const auto obj = js::parse(payload);
        if (!obj || !obj->is_object()) continue;  // partial / non-JSON lines are ignored
        const Json* choices = obj->find("choices");
        if (!choices || !choices->is_array() || choices->items().empty()) continue;
        const Json& first = choices->items()[0];
        const Json* delta = first.is_object() ? first.find("delta") : nullptr;
        const Json* content = delta && delta->is_object() ? delta->find("content") : nullptr;
        if (content && content->is_string() && !content->as_string().empty()) {
            full += content->as_string();
            on_token(content->as_string());
        }
    }
    return full;
}

std::string chat(const std::vector<ChatMessage>& messages, const OllamaClientOptions& opts) {
    const http::Response res = post(messages, opts, false);
    if (!res.ok()) throw_http(res);
    const auto data = js::parse(res.body);
    if (!data) throw std::runtime_error("Unexpected token in JSON");  // res.json() SyntaxError
    if (data->is_null()) throw std::runtime_error("Cannot read properties of null (reading 'choices')");
    const Json* choices = data->find("choices");
    if (!choices || !choices->is_array() || choices->items().empty()) return "";
    const Json& first = choices->items()[0];
    const Json* message = first.is_object() ? first.find("message") : nullptr;
    const Json* content = message && message->is_object() ? message->find("content") : nullptr;
    return content && content->is_string() ? str::trim(content->as_string()) : "";
}

}  // namespace lictor::local_agent
