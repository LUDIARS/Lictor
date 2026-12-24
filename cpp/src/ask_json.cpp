// Domain: ask-marker-relay
// src/ask-json.ts
#include "lictor/ask_json.hpp"

#include <cstdio>
#include <string_view>

#include "lictor/text.hpp"

namespace lictor {

namespace {

// /```ask[^\n]*\n/.exec(text): {index, length}
std::optional<std::pair<std::size_t, std::size_t>> find_fence(const std::string& text) {
    const std::size_t at = text.find("```ask");
    if (at == std::string::npos) return std::nullopt;
    const std::size_t nl = text.find('\n', at + 6);
    if (nl == std::string::npos) return std::nullopt;
    return std::make_pair(at, nl + 1 - at);
}

// Index one past the closing brace of the object starting at obj_start, or npos.
std::size_t balanced_end(const std::string& text, std::size_t obj_start) {
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (std::size_t i = obj_start; i < text.size(); ++i) {
        const char ch = text[i];
        if (in_str) {
            if (esc) esc = false;
            else if (ch == '\\') esc = true;
            else if (ch == '"') in_str = false;
            continue;
        }
        if (ch == '"') {
            in_str = true;
            continue;
        }
        if (ch == '{') ++depth;
        else if (ch == '}') {
            --depth;
            if (depth == 0) return i + 1;
        }
    }
    return std::string::npos;
}

// text.replace(/\n{3,}/g, "\n\n")
std::string collapse_blank_lines(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '\n') {
            out += text[i++];
            continue;
        }
        std::size_t j = i;
        while (j < text.size() && text[j] == '\n') ++j;
        const std::size_t run = j - i;
        out.append(run >= 3 ? 2 : run, '\n');
        i = j;
    }
    return out;
}

// One code point at i (UTF-8); returns its length, 1 for invalid bytes.
std::size_t code_point_at(const std::string& s, std::size_t i, char32_t& cp) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    std::size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + len > s.size()) len = 1;
    if (len == 1) {
        cp = c < 0x80 ? c : 0xFFFD;
        return 1;
    }
    cp = c & (0x7F >> len);
    for (std::size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    return len;
}

// JS RegExp \s
bool is_js_space(char32_t c) {
    return c == 0x09 || c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0D || c == 0x20 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F ||
           c == 0x3000 || c == 0xFEFF;
}

// out.replace(/,(\s*[}\]])/g, "$1")
std::string strip_trailing_commas(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == ',') {
            std::size_t j = i + 1;
            while (j < s.size()) {
                char32_t cp;
                const std::size_t n = code_point_at(s, j, cp);
                if (!is_js_space(cp)) break;
                j += n;
            }
            if (j < s.size() && (s[j] == '}' || s[j] == ']')) continue;  // drop the comma
        }
        out += s[i];
    }
    return out;
}

bool is_valid_escape(char c) {
    return c == '"' || c == '\\' || c == '/' || c == 'b' || c == 'f' || c == 'n' || c == 'r' || c == 't' || c == 'u';
}

}  // namespace

std::optional<std::string> extract_ask_json_text(const std::string& text) {
    const auto fence = find_fence(text);
    if (!fence) return std::nullopt;
    const std::size_t from = fence->first + fence->second;
    const std::size_t obj_start = text.find('{', from);
    if (obj_start == std::string::npos) return std::nullopt;
    const std::size_t end = balanced_end(text, obj_start);
    if (end == std::string::npos) return std::nullopt;  // the output was cut before the closing brace
    return text.substr(obj_start, end - obj_start);
}

std::string strip_ask_block(const std::string& text) {
    const auto fence = find_fence(text);
    if (!fence) return text;
    const std::size_t fence_start = fence->first;
    const std::size_t from = fence_start + fence->second;
    const std::size_t obj_start = text.find('{', from);
    if (obj_start == std::string::npos) return text;  // an ask fence without JSON: leave it alone

    const std::size_t obj_end = balanced_end(text, obj_start);
    if (obj_end == std::string::npos) {
        // The JSON never closed: drop everything from the fence on.
        return js_trim_utf8(collapse_blank_lines(text.substr(0, fence_start)));
    }
    const std::size_t closing = text.find("```", obj_end);
    const std::size_t block_end = closing == std::string::npos ? obj_end : closing + 3;
    const std::string merged = text.substr(0, fence_start) + text.substr(block_end);
    return js_trim_utf8(collapse_blank_lines(merged));
}

std::string repair_json(const std::string& raw) {
    static constexpr std::string_view kLeftQuote = "\xE2\x80\x9C";   // “
    static constexpr std::string_view kRightQuote = "\xE2\x80\x9D";  // ”
    std::string out;
    out.reserve(raw.size() + 16);
    bool in_str = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        char ch = raw[i];
        // Full-width double quotes used as delimiters count as '"' (open and close).
        const std::string_view rest(raw.data() + i, raw.size() - i);
        if (rest.starts_with(kLeftQuote) || rest.starts_with(kRightQuote)) {
            ch = '"';
            i += 2;
        }
        if (!in_str) {
            if (ch == '"') in_str = true;
            out += ch;
            continue;
        }
        // Inside a string literal.
        if (ch == '\\') {
            if (i + 1 < raw.size() && is_valid_escape(raw[i + 1])) {
                out += ch;
                out += raw[i + 1];
                ++i;
            } else {
                // Invalid escape (a Windows path's \D ...): double the backslash.
                out += "\\\\";
            }
            continue;
        }
        if (ch == '"') {
            out += ch;
            in_str = false;
            continue;
        }
        const unsigned char code = static_cast<unsigned char>(ch);
        if (code < 0x20) {
            if (ch == '\n') out += "\\n";
            else if (ch == '\r') out += "\\r";
            else if (ch == '\t') out += "\\t";
            else {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", code);
                out += buf;
            }
            continue;
        }
        out += ch;
    }
    return strip_trailing_commas(out);
}

std::optional<Json> parse_lenient_json(const std::string& raw) {
    if (auto v = js::parse(raw)) return v;
    if (auto v = js::parse(repair_json(raw))) return v;
    return std::nullopt;
}

}  // namespace lictor
