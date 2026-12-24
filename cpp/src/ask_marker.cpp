// Domain: ask-marker-relay
// src/ask-marker.ts
#include "lictor/ask_marker.hpp"

#include "lictor/ask_json.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

const char* const ASK_MARKER_COMMON = R"ASK(# ユーザへの選択提示 (Lictor relay)

このセッションは Lictor にラップされ、リモート (Discord 等) から回答される可能性があります。対話 picker はリレー越しに回答できないため、ユーザに選択や判断を求めるときは次のテキストプロトコルを使ってください。

- 情報文字列 `ask` を付けたフェンスドコードブロックを**ちょうど1つ**出力し、JSON オブジェクトを1つ入れて、そのままターンを終了して返信を待ってください。形式:

```ask
{"question":"<ユーザの言語での質問>","multiSelect":false,"options":[{"label":"<短いラベル>","description":"<任意の補足>"},{"label":"..."}]}
```

- 複数選択を許す場合は "multiSelect": true にしてください。
- ユーザには常に暗黙の「その他 / 自由文」回答があります。"Other" を選択肢に足す必要はありません。自由文が妥当な場面ではそう促してください。
- ブロックを出したらターンを終了します。ユーザの次のメッセージ (ラベル / 複数ラベル / 自由文) が回答です。それに従って続行してください。
- 選択肢の無い純粋な自由質問は、ブロック無しで普通のテキストで尋ねてください。
- ラベルは短く、ニュアンスは "description" に入れてください。
)ASK";

const char* const ASK_MARKER_CLAUDE_ADDENDUM = R"ASK(
## ツールの注意 (Claude Code)

- **AskUserQuestion は使えません。** このセッションでの回答経路は上記の `ask` マーカーだけです。
- AskUserQuestion の対話 picker はリレー越しに回答できないため、呼んでもユーザには届かず、セッションが無言で停止します。
- 選択肢を示したいときは必ず `ask` マーカーを出力してターンを終えてください。
)ASK";

const char* const ASK_MARKER_CLAUDE_ADDENDUM_INTERACTIVE = R"ASK(
## ツールの注意 (Claude Code)

- 選択肢を提示するときは組み込みの AskUserQuestion ではなく、上記の `ask` マーカーを使ってください。
- AskUserQuestion の対話 picker は Lictor のリレー (Discord 等) 越しには回答できないため、リモートから見ているユーザには届きません。
)ASK";

const char* const ASK_MARKER_SKILL_NAME = "lictor-ask-marker";
const char* const ASK_MARKER_SKILL_DESCRIPTION =
    "ユーザに選択肢や判断を求めるときは ask マーカー (```ask + JSON) で質問する。Lictor がリモート回答に変換する。";
const char* const ASK_MARKER_SKILL_BODY = ASK_MARKER_COMMON;

namespace {

// JS RegExp \s
bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

// raw.replace(/\s+/g, " ")
std::string collapse_whitespace(const std::string& raw) {
    std::u32string out;
    bool in_space = false;
    for (char32_t c : decode_utf8_lossy(raw)) {
        if (is_js_space(c)) {
            if (!in_space) out.push_back(U' ');
            in_space = true;
        } else {
            out.push_back(c);
            in_space = false;
        }
    }
    return encode_utf8(out);
}

void log_ask_marker_failure(const std::string& reason, const std::string& raw) {
    try {
        const std::string preview = str::slice_units(collapse_whitespace(raw), 160);
        platform::write_fd(2, "[ask-marker] dropped question (" + reason + "): " + preview + "\n");
    } catch (...) {
        /* best-effort */
    }
}

}  // namespace

Json AskMarker::to_json() const {
    Json o = Json::object();
    o.set("question", question);
    o.set("multiSelect", multi_select);
    Json opts = Json::array();
    for (const auto& opt : options) opts.push_back(opt.to_json());
    o.set("options", std::move(opts));
    return o;
}

std::string render_ask_marker_fallback(const AskMarker& marker) {
    const std::string json = str::replace_all(js::stringify(marker.to_json()), "`", "\\u0060");
    return "```ask\n" + json + "\n```";
}

std::string ask_marker_claude_system_prompt() {
    return std::string(ASK_MARKER_COMMON) + ASK_MARKER_CLAUDE_ADDENDUM;
}

std::string claude_ask_marker_system_prompt(bool ask_user_question_disabled) {
    return std::string(ASK_MARKER_COMMON) +
           (ask_user_question_disabled ? ASK_MARKER_CLAUDE_ADDENDUM : ASK_MARKER_CLAUDE_ADDENDUM_INTERACTIVE);
}

std::string write_ask_marker_prompt(const std::string& session_dir, bool ask_user_question_disabled) {
    const std::string path = node_path::native::join({session_dir, "ask-marker-system-prompt.txt"});
    fsx::write_text(path, claude_ask_marker_system_prompt(ask_user_question_disabled));
    return path;
}

std::optional<AskMarker> detect_ask_marker(const std::string& line) {
    const auto msg = js::parse(line);
    if (!msg || !msg->is_object()) return std::nullopt;
    const Json* type = msg->find("type");
    if (!type || !type->is_string() || type->as_string() != "assistant") return std::nullopt;
    const Json* message = msg->find("message");
    const Json* content = message && message->is_object() ? message->find("content") : nullptr;
    std::string text;
    if (content && content->is_array()) {
        for (const Json& part : content->items()) {
            if (!part.is_object()) continue;
            const Json* t = part.find("type");
            const Json* tx = part.find("text");
            if (t && t->is_string() && t->as_string() == "text" && tx && tx->is_string()) text += tx->as_string() + "\n";
        }
    } else if (content && content->is_string()) {
        text = content->as_string();
    }
    if (text.empty()) return std::nullopt;
    return parse_ask_marker_text(text);
}

std::optional<AskMarker> parse_ask_marker_text(const std::string& text) {
    const auto raw = extract_ask_json_text(text);
    if (!raw) return std::nullopt;
    const auto obj = parse_lenient_json(*raw);
    if (!obj || !js::truthy(*obj) || !(obj->is_object() || obj->is_array())) {
        log_ask_marker_failure("json-unparseable", *raw);
        return std::nullopt;
    }
    const Json* q = obj->is_object() ? obj->find("question") : nullptr;
    const std::string question = q && q->is_string() ? str::trim(q->as_string()) : "";
    if (question.empty()) {
        log_ask_marker_failure("missing-question", *raw);
        return std::nullopt;
    }
    const Json* raw_options = obj->find("options");
    auto options = extract_options(raw_options ? *raw_options : Json());
    if (options.empty()) {
        log_ask_marker_failure("no-options", *raw);
        return std::nullopt;
    }
    const Json* ms = obj->find("multiSelect");
    return AskMarker{question, ms && ms->is_bool() && ms->as_bool(), std::move(options)};
}

}  // namespace lictor
