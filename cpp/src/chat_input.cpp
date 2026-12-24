// Domain: session-coordination
#include "lictor/chat_input.hpp"

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

bool is_strict_utf8(const std::string& b) {
    std::size_t i = 0;
    const std::size_t n = b.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(b[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        std::size_t len;
        unsigned char lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
        } else {
            return false;
        }
        if (i + len > n) return false;
        const unsigned char c1 = static_cast<unsigned char>(b[i + 1]);
        if (c1 < lo || c1 > hi) return false;
        for (std::size_t k = 2; k < len; ++k) {
            const unsigned char ck = static_cast<unsigned char>(b[i + k]);
            if (ck < 0x80 || ck > 0xBF) return false;
        }
        i += len;
    }
    return true;
}

namespace {
ChatText decode_raw(const std::string& bytes) {
    if (!is_strict_utf8(bytes)) return {std::nullopt, "invalid_utf8"};
    std::string text = bytes;
    if (str::starts_with(text, "\xEF\xBB\xBF")) text = text.substr(3);
    if (str::trim(text).empty()) return {std::nullopt, "empty_text"};
    return {text, std::nullopt};
}
}  // namespace

ChatText decode_chat_text(const std::string& bytes) {
    // contract C-2 (observe): the result preserves the decoded text exactly.
    return contract::observe<ChatText>(
        {"C-2", "e3b49989", "src/chat-input.ts:11"}, {}, [&] { return decode_raw(bytes); },
        [&](const ChatText& result) -> contract::Verdict {
            if (!is_strict_utf8(bytes))
                return result.error == "invalid_utf8" ? contract::Verdict{} : "invalid UTF-8 rejection mismatch";
            std::string expected = bytes;
            if (str::starts_with(expected, "\xEF\xBB\xBF")) expected = expected.substr(3);
            if (str::trim(expected).empty())
                return result.error == "empty_text" ? contract::Verdict{} : "empty text rejection mismatch";
            return result.text && *result.text == expected ? contract::Verdict{} : "chat text preservation mismatch";
        });
}

ChatInput resolve_chat_input(const std::vector<std::string>& args) {
    if (args.empty() || args[0].empty() || str::starts_with(args[0], "--text-file")) return {"", "", "invalid_arguments"};
    const std::string& channel = args[0];
    const std::vector<std::string> body(args.begin() + 1, args.end());
    bool has_file = false;
    for (const auto& a : body)
        if (a == "--text-file" || str::starts_with(a, "--text-file=")) has_file = true;
    if (!has_file) {
        const std::string text = str::join(body, " ");
        if (text.empty()) return {"", "", "invalid_arguments"};
        return {channel, text, std::nullopt};
    }
    if (body.size() != 2 || body[0] != "--text-file" || body[1].empty() || str::starts_with(body[1], "--"))
        return {"", "", "invalid_arguments"};
    const auto bytes = fsx::read_bytes(body[1]);
    if (!bytes) return {"", "", "file_read_failed"};
    const ChatText r = decode_chat_text(*bytes);
    if (r.error) return {"", "", r.error};
    return {channel, *r.text, std::nullopt};
}

}  // namespace lictor
