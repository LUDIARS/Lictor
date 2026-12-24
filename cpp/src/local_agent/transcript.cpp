// Domain: local-agent
// src/local-agent/transcript.ts
#include "lictor/local_agent/transcript.hpp"

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor::local_agent {

namespace {

void append(const std::string& path, const Json& frame) {
    try {
        fsx::append_text(path, js::stringify(frame) + "\n");
    } catch (...) {
        // 永続化失敗はセッションを止めない (best-effort)。
    }
}

bool is_compaction(const Json& f) {
    const Json* k = f.is_object() ? f.find("kind") : nullptr;
    return k && k->is_string() && k->as_string() == "compaction";
}

// A frame's role / content as text (a field that is not a string reads as "").
ChatMessage message_of(const Json& f) {
    auto field = [&](const char* key) -> std::string {
        const Json* v = f.is_object() ? f.find(key) : nullptr;
        return v && v->is_string() ? v->as_string() : "";
    };
    return ChatMessage{field("role"), field("content")};
}

}  // namespace

std::string transcript_path(const std::string& sessions_dir, const std::string& session_id) {
    fsx::mkdirp(sessions_dir);
    // /[^a-zA-Z0-9._-]/g per UTF-16 unit: an astral character becomes "--".
    std::string safe;
    for (const char32_t c : decode_utf8_lossy(session_id)) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-';
        if (ok) safe.push_back(static_cast<char>(c));
        else safe += c > 0xFFFF ? "--" : "-";
    }
    return node_path::native::join({sessions_dir, safe + ".jsonl"});
}

void append_message(const std::string& path, const std::string& role, const std::string& content) {
    append(path, Json::object({{"ts", static_cast<double>(rt::now_ms())}, {"role", role}, {"content", content}}));
}

void append_compaction(const std::string& path, const std::string& summary, double dropped) {
    append(path, Json::object({{"ts", static_cast<double>(rt::now_ms())},
                               {"role", "system"},
                               {"kind", "compaction"},
                               {"summary", summary},
                               {"dropped", dropped}}));
}

std::vector<ChatMessage> load_live_messages(const std::string& path) {
    if (!fsx::exists(path)) return {};
    const auto raw = fsx::read_text(path);
    if (!raw) return {};
    std::vector<Json> frames;
    for (const auto& line : str::split(*raw, "\n")) {
        const std::string s = str::trim(line);
        if (s.empty()) continue;
        if (auto v = js::parse(s)) frames.push_back(std::move(*v));  // 壊れた行はスキップ
    }
    std::ptrdiff_t last = -1;
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(frames.size()) - 1; i >= 0; --i) {
        if (is_compaction(frames[static_cast<std::size_t>(i)])) {
            last = i;
            break;
        }
    }
    std::vector<ChatMessage> out;
    std::size_t from = 0;
    if (last >= 0) {
        const Json* summary = frames[static_cast<std::size_t>(last)].find("summary");
        // `${c.summary}`: a string as is; other values approximated by their JSON text.
        const std::string text = !summary ? "undefined"
                                 : summary->is_string() ? summary->as_string()
                                                        : js::stringify(*summary);
        out.push_back({"system", "これまでの会話の要約:\n" + text});
        from = static_cast<std::size_t>(last) + 1;
    }
    for (std::size_t i = from; i < frames.size(); ++i) {
        if (!is_compaction(frames[i])) out.push_back(message_of(frames[i]));
    }
    return out;
}

}  // namespace lictor::local_agent
