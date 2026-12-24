// Domain: native-runtime
#include "lictor/text.hpp"

#include <cstdint>

namespace lictor {
namespace {

constexpr char32_t kReplacement = 0xFFFD;

bool is_c0_or_del(char32_t c) { return c <= 0x1F || c == 0x7F; }

// ECMAScript WhiteSpace + LineTerminator (what String.prototype.trim removes).
bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20:
        case 0xA0: case 0x1680: case 0x2028: case 0x2029: case 0x202F:
        case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

std::u32string strip_c0_del(std::u32string_view in) {
    std::u32string out;
    out.reserve(in.size());
    for (char32_t c : in) {
        if (!is_c0_or_del(c)) out.push_back(c);
    }
    return out;
}

// String.prototype.slice(0, n) on UTF-16 code units. A cut through a
// surrogate pair leaves a lone high surrogate in JS; every Node writer we
// care about (stdout, pty, Buffer) encodes that as U+FFFD, so emit that.
std::u32string slice_utf16(std::u32string_view in, std::size_t max_units) {
    std::u32string out;
    std::size_t units = 0;
    for (char32_t c : in) {
        const std::size_t width = c > 0xFFFF ? 2 : 1;
        if (units + width > max_units) {
            if (units < max_units) out.push_back(kReplacement);
            break;
        }
        out.push_back(c);
        units += width;
    }
    return out;
}

std::u32string js_trim(std::u32string_view in) {
    std::size_t begin = 0;
    std::size_t end = in.size();
    while (begin < end && is_js_space(in[begin])) ++begin;
    while (end > begin && is_js_space(in[end - 1])) --end;
    return std::u32string(in.substr(begin, end - begin));
}

}  // namespace

std::u32string decode_utf8_lossy(std::string_view bytes) {
    std::u32string out;
    out.reserve(bytes.size());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): char を符号なしのバイトとして読む (§C2.5)
    const auto* s = reinterpret_cast<const unsigned char*>(bytes.data());
    const std::size_t n = bytes.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char b0 = s[i];
        if (b0 < 0x80) { out.push_back(b0); ++i; continue; }
        std::size_t need = 0;
        char32_t cp = 0;
        unsigned char lo = 0x80, hi = 0xBF;
        if (b0 >= 0xC2 && b0 <= 0xDF) { need = 1; cp = b0 & 0x1F; }
        else if (b0 >= 0xE0 && b0 <= 0xEF) {
            need = 2; cp = b0 & 0x0F;
            if (b0 == 0xE0) lo = 0xA0;
            if (b0 == 0xED) hi = 0x9F;  // no UTF-16 surrogates
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            need = 3; cp = b0 & 0x07;
            if (b0 == 0xF0) lo = 0x90;
            if (b0 == 0xF4) hi = 0x8F;
        } else { out.push_back(kReplacement); ++i; continue; }
        std::size_t j = i + 1;
        std::size_t got = 0;
        bool bad = false;
        while (got < need) {
            if (j >= n) { bad = true; break; }
            const unsigned char b = s[j];
            const unsigned char l = got == 0 ? lo : 0x80;
            const unsigned char h = got == 0 ? hi : 0xBF;
            if (b < l || b > h) { bad = true; break; }
            cp = (cp << 6) | (b & 0x3F);
            ++j; ++got;
        }
        // WHATWG: one U+FFFD per maximal subpart, then resume at the
        // offending byte (j), not after it.
        if (bad) { out.push_back(kReplacement); i = j; continue; }
        out.push_back(cp);
        i = j;
    }
    return out;
}

std::string encode_utf8(std::u32string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char32_t c : text) {
        if (c >= 0xD800 && c <= 0xDFFF) c = kReplacement;
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

std::string js_trim_utf8(std::string_view text) { return encode_utf8(js_trim(decode_utf8_lossy(text))); }

std::string sanitize_title(std::string_view text) {
    const auto stripped = strip_c0_del(decode_utf8_lossy(text));
    return encode_utf8(slice_utf16(stripped, kMaxTitleUnits));
}

std::string sanitize_rename_arg(std::string_view text) {
    auto s = strip_c0_del(decode_utf8_lossy(text));
    std::size_t slashes = 0;
    while (slashes < s.size() && s[slashes] == U'/') ++slashes;
    s.erase(0, slashes);
    return encode_utf8(slice_utf16(js_trim(s), kMaxRenameUnits));
}

std::string sanitize_key_seq(std::string_view text) {
    std::u32string out;
    for (char32_t c : decode_utf8_lossy(text)) {
        const bool drop = c <= 0x07 || c == 0x0B || c == 0x0C || (c >= 0x0E && c <= 0x1A) ||
                          (c >= 0x1C && c <= 0x1F);
        if (!drop) out.push_back(c);
    }
    return encode_utf8(out);
}

std::optional<std::string> sanitize_slash_cmd(std::string_view cmd) {
    auto s = js_trim(decode_utf8_lossy(cmd));
    std::size_t slashes = 0;
    while (slashes < s.size() && s[slashes] == U'/') ++slashes;
    s.erase(0, slashes);
    std::string ascii;
    for (char32_t c : s) {
        // toLowerCase of non-ASCII never yields [a-z0-9-] except for
        // U+0130 / U+212A (KELVIN SIGN -> 'k'). Mirror the JS result.
        if (c == 0x212A) c = U'k';
        if (c >= U'A' && c <= U'Z') c = c - U'A' + U'a';
        if (c > 0x7F) return std::nullopt;
        ascii.push_back(static_cast<char>(c));
    }
    if (ascii.empty() || ascii.size() > 41) return std::nullopt;
    if (ascii[0] < 'a' || ascii[0] > 'z') return std::nullopt;
    for (char c : ascii) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return std::nullopt;
    }
    return ascii;
}

}  // namespace lictor
