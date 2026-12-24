// Domain: ask-marker-relay
// src/answer-code.ts
#include "lictor/answer_code.hpp"

#include <algorithm>
#include <cmath>

#include "lictor/text.hpp"

namespace lictor {

namespace {

// JS whitespace + line terminators (String.prototype.trim / RegExp \s).
bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

bool is_ascii_alnum(char32_t c) {
    return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9');
}

std::u32string trim_start(const std::u32string& s) {
    std::size_t i = 0;
    while (i < s.size() && is_js_space(s[i])) ++i;
    return s.substr(i);
}

std::u32string trim(const std::u32string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && is_js_space(s[b])) ++b;
    while (e > b && is_js_space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// "A" -> 0, "27" -> 26. nullopt when the token is not a code.
std::optional<double> code_to_index(const std::u32string& token) {
    if (token.size() == 1 && ((token[0] >= U'A' && token[0] <= U'Z') || (token[0] >= U'a' && token[0] <= U'z'))) {
        const char32_t up = token[0] >= U'a' ? token[0] - 32 : token[0];
        return static_cast<double>(up - U'A');
    }
    if (!token.empty() && std::all_of(token.begin(), token.end(), [](char32_t c) { return c >= U'0' && c <= U'9'; })) {
        std::string ascii(token.begin(), token.end());
        const double ordinal = str::to_number(ascii).value_or(NAN);
        return ordinal >= 1 ? std::optional<double>(ordinal - 1) : std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

std::vector<double> parse_option_codes(const std::string& text, double option_count) {
    if (text.empty() || !(option_count > 0)) return {};
    std::vector<double> indices;
    std::u32string rest = trim_start(decode_utf8_lossy(text));
    // /^\[([A-Za-z0-9][A-Za-z0-9,\s]*)\]/
    for (;;) {
        if (rest.size() < 3 || rest[0] != U'[' || !is_ascii_alnum(rest[1])) break;
        std::size_t i = 2;
        while (i < rest.size() && (is_ascii_alnum(rest[i]) || rest[i] == U',' || is_js_space(rest[i]))) ++i;
        if (i >= rest.size() || rest[i] != U']') break;
        const std::u32string group = rest.substr(1, i - 1);
        std::size_t start = 0;
        for (;;) {
            const std::size_t comma = group.find(U',', start);
            const std::u32string token = trim(group.substr(start, comma == std::u32string::npos ? std::u32string::npos : comma - start));
            const auto index = code_to_index(token);
            if (index && *index < option_count &&
                std::find(indices.begin(), indices.end(), *index) == indices.end()) {
                indices.push_back(*index);
            }
            if (comma == std::u32string::npos) break;
            start = comma + 1;
        }
        rest = trim_start(rest.substr(i + 1));
    }
    return indices;
}

std::optional<AnswerQuestionBody> build_text_answer_body(double question_id, const std::string& reply,
                                                         const AskMarker& marker) {
    if (reply.empty()) return std::nullopt;
    const auto indices = parse_option_codes(reply, static_cast<double>(marker.options.size()));
    if (indices.empty()) return std::nullopt;
    AnswerQuestionBody body;
    body.question_id = question_id;
    if (indices.size() > 1 && marker.multi_select) {
        body.answer_indices = indices;
    } else {
        body.answer_index = indices[0];
    }
    return body;
}

}  // namespace lictor
