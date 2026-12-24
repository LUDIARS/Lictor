// Domain: native-runtime
#include "lictor/node_path.hpp"

#include "lictor/platform.hpp"
#include "lictor/text.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace lictor::node_path {
namespace {

bool is_posix_sep(char c) { return c == '/'; }
bool is_win_sep(char c) { return c == '/' || c == '\\'; }

// normalizeString from lib/path.js. posix: separator '/', only '/' splits;
// win32: separator '\\', both '/' and '\\' split.
std::string normalize_string(std::string_view path, bool allow_above_root, char separator = '/',
                             bool (*is_sep)(char) = is_posix_sep) {
    std::string res;
    std::ptrdiff_t last_segment_length = 0;
    std::ptrdiff_t last_slash = -1;
    int dots = 0;
    char code = 0;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        if (i < path.size()) code = path[i];
        else if (is_sep(code)) break;
        else code = '/';
        if (is_sep(code)) {
            if (last_slash == static_cast<std::ptrdiff_t>(i) - 1 || dots == 1) {
                // noop
            } else if (dots == 2) {
                if (res.size() < 2 || last_segment_length != 2 || res[res.size() - 1] != '.' ||
                    res[res.size() - 2] != '.') {
                    if (res.size() > 2) {
                        const auto idx = res.rfind(separator);
                        if (idx == std::string::npos) {
                            res.clear();
                            last_segment_length = 0;
                        } else {
                            res.resize(idx);
                            const auto prev = res.rfind(separator);
                            last_segment_length = prev == std::string::npos
                                ? static_cast<std::ptrdiff_t>(res.size())
                                : static_cast<std::ptrdiff_t>(res.size() - 1 - prev);
                        }
                        last_slash = static_cast<std::ptrdiff_t>(i);
                        dots = 0;
                        continue;
                    } else if (!res.empty()) {
                        res.clear();
                        last_segment_length = 0;
                        last_slash = static_cast<std::ptrdiff_t>(i);
                        dots = 0;
                        continue;
                    }
                }
                if (allow_above_root) {
                    res += res.empty() ? std::string("..") : std::string(1, separator) + "..";
                    last_segment_length = 2;
                }
            } else {
                const std::string seg(path.substr(static_cast<std::size_t>(last_slash + 1), i - static_cast<std::size_t>(last_slash + 1)));
                if (!res.empty()) res += std::string(1, separator) + seg;
                else res = seg;
                last_segment_length = static_cast<std::ptrdiff_t>(i) - last_slash - 1;
            }
            last_slash = static_cast<std::ptrdiff_t>(i);
            dots = 0;
        } else if (code == '.' && dots != -1) {
            ++dots;
        } else {
            dots = -1;
        }
    }
    return res;
}

}  // namespace

bool is_absolute(std::string_view p) { return !p.empty() && p[0] == '/'; }

std::string normalize(std::string_view p) {
    if (p.empty()) return ".";
    const bool abs = p[0] == '/';
    const bool trailing = p.back() == '/';
    std::string out = normalize_string(p, !abs);
    if (out.empty()) {
        if (abs) return "/";
        return trailing ? "./" : ".";
    }
    if (trailing) out += "/";
    return abs ? "/" + out : out;
}

std::string join(const std::vector<std::string>& parts) {
    std::string joined;
    for (const auto& part : parts) {
        if (part.empty()) continue;
        joined += joined.empty() ? part : "/" + part;
    }
    return joined.empty() ? "." : normalize(joined);
}

std::string resolve(const std::string& cwd, const std::vector<std::string>& parts) {
    std::string resolved;
    bool abs = false;
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(parts.size()) - 1; i >= -1 && !abs; --i) {
        const std::string& path = i >= 0 ? parts[static_cast<std::size_t>(i)] : cwd;
        if (path.empty()) continue;
        resolved = path + "/" + resolved;
        abs = path[0] == '/';
    }
    resolved = normalize_string(resolved, !abs);
    if (abs) return "/" + resolved;
    return resolved.empty() ? "." : resolved;
}

std::string dirname(std::string_view p) {
    if (p.empty()) return ".";
    const bool has_root = p[0] == '/';
    std::ptrdiff_t end = -1;
    bool matched_slash = true;
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(p.size()) - 1; i >= 1; --i) {
        if (p[static_cast<std::size_t>(i)] == '/') {
            if (!matched_slash) {
                end = i;
                break;
            }
        } else {
            matched_slash = false;
        }
    }
    if (end == -1) return has_root ? "/" : ".";
    if (has_root && end == 1) return "//";
    return std::string(p.substr(0, static_cast<std::size_t>(end)));
}

std::string relative(const std::string& cwd, const std::string& from_in, const std::string& to_in) {
    if (from_in == to_in) return "";
    const std::string from = resolve(cwd, {from_in});
    const std::string to = resolve(cwd, {to_in});
    if (from == to) return "";
    // Both are absolute and normalized ("/" or "/a/b").
    auto split = [](const std::string& p) {
        std::vector<std::string> out;
        std::size_t start = 1;
        while (start <= p.size()) {
            const auto slash = p.find('/', start);
            const auto end = slash == std::string::npos ? p.size() : slash;
            if (end > start) out.push_back(p.substr(start, end - start));
            start = end + 1;
        }
        return out;
    };
    const auto a = split(from);
    const auto b = split(to);
    std::size_t common = 0;
    while (common < a.size() && common < b.size() && a[common] == b[common]) ++common;
    std::string out;
    for (std::size_t i = common; i < a.size(); ++i) out += out.empty() ? ".." : "/..";
    for (std::size_t i = common; i < b.size(); ++i) out += (out.empty() ? "" : "/") + b[i];
    return out;
}

// ---------------------------------------------------------------------------
// path.win32, ported line by line from Node 22 lib/path.js. The parsers only
// ever compare against ASCII ('\\', '/', ':', '.', drive letters), so working
// on UTF-8 bytes finds the same boundaries as Node's UTF-16 indices. The two
// places that index or case-fold non-ASCII text (the drive-cwd check in
// resolve, and relative) work in UTF-16 like Node does.
namespace win32 {
namespace {

char at(std::string_view p, std::size_t i) { return i < p.size() ? p[i] : '\0'; }
bool is_sep(char c) { return is_win_sep(c); }
bool is_device_root(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

std::u16string to_u16(std::string_view s) {
    std::u16string out;
    for (char32_t c : decode_utf8_lossy(s)) {
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(c));
        }
    }
    return out;
}

std::string from_u16(std::u16string_view s) {
    std::u32string cps;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char16_t u = s[i];
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            cps.push_back(0x10000 + ((static_cast<char32_t>(u) - 0xD800) << 10) + (s[i + 1] - 0xDC00));
            ++i;
        } else if (u >= 0xD800 && u <= 0xDFFF) {
            cps.push_back(0xFFFD);  // a lone surrogate cannot be written as UTF-8
        } else {
            cps.push_back(u);
        }
    }
    return encode_utf8(cps);
}

struct LowerRun {
    char32_t first, last;
    std::int32_t delta, stride;
};
constexpr LowerRun kLowerRuns[] = {
#include "js_lower_table.inc"
};

// String.prototype.toLowerCase (full Unicode table generated from Node, see
// tests/gen-lower-table.mjs). Works on code points; a lone surrogate passes
// through unchanged as in JS.
std::u16string lower16(std::u16string_view s) {
    std::u16string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t c = s[i];
        bool pair = false;
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            pair = true;
        }
        if (c == 0x130) {
            out += u"i\u0307";
            continue;
        }
        const auto* it = std::upper_bound(std::begin(kLowerRuns), std::end(kLowerRuns), c,
                                          [](char32_t v, const LowerRun& r) { return v < r.first; });
        if (it != std::begin(kLowerRuns)) {
            const LowerRun& r = *(it - 1);
            if (c <= r.last && (c - r.first) % static_cast<char32_t>(r.stride) == 0)
                c = static_cast<char32_t>(static_cast<std::int32_t>(c) + r.delta);
        }
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(c));
        }
        if (pair) ++i;
    }
    return out;
}

// isWindowsReservedName(path, colonIndex): path.slice(0, colonIndex) upper-
// cased is one of the DOS device names. colonIndex -1 drops the last UTF-16
// unit, as slice(0, -1) does.
bool is_reserved_name(std::string_view path, std::ptrdiff_t colon_index) {
    std::string_view head;
    if (colon_index >= 0) {
        head = path.substr(0, std::min<std::size_t>(static_cast<std::size_t>(colon_index), path.size()));
    } else {
        if (path.empty()) return false;
        std::size_t start = path.size() - 1;
        while (start > 0 && (static_cast<unsigned char>(path[start]) & 0xC0) == 0x80) --start;
        // An astral char is two units; dropping one leaves a lone surrogate,
        // which never names a device.
        if (static_cast<unsigned char>(path[start]) >= 0xF0) return false;
        head = path.substr(0, start);
    }
    std::string up(head);
    for (char& c : up)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    static constexpr std::string_view kNames[] = {
        "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
        "COM\xc2\xb9", "COM\xc2\xb2", "COM\xc2\xb3", "LPT\xc2\xb9", "LPT\xc2\xb2", "LPT\xc2\xb3"};
    for (auto n : kNames)
        if (up == n) return true;
    return false;
}

std::ptrdiff_t index_of(std::string_view s, char c, std::size_t from = 0) {
    const auto i = s.find(c, from);
    return i == std::string_view::npos ? -1 : static_cast<std::ptrdiff_t>(i);
}

// UTF-16 unit at index i, as charCodeAt; 0 when out of range.
char16_t unit_at(std::string_view s, std::size_t i) {
    const auto u = to_u16(s.substr(0, std::min(s.size(), i * 4 + 4)));
    return i < u.size() ? u[i] : 0;
}

// Parses the UNC part after a leading double separator: returns j and fills
// first_part / last as Node's loops do. matched is false when no share part.
struct Unc {
    bool matched = false;
    std::size_t first_end = 0;  // end of first_part
    std::size_t last = 0;
    std::size_t j = 0;
};
Unc match_unc(std::string_view path) {
    Unc u;
    const std::size_t len = path.size();
    std::size_t j = 2, last = j;
    while (j < len && !is_sep(path[j])) ++j;
    if (j < len && j != last) {
        u.first_end = j;
        last = j;
        while (j < len && is_sep(path[j])) ++j;
        if (j < len && j != last) {
            last = j;
            while (j < len && !is_sep(path[j])) ++j;
            u.matched = true;
            u.last = last;
            u.j = j;
        }
    }
    return u;
}

}  // namespace

std::string js_to_lower(std::string_view s) { return from_u16(lower16(to_u16(s))); }

bool is_absolute(std::string_view p) {
    if (p.empty()) return false;
    const char code = p[0];
    return is_sep(code) || (p.size() > 2 && is_device_root(code) && p[1] == ':' && is_sep(p[2]));
}

std::string normalize(std::string_view path) {
    const std::size_t len = path.size();
    if (len == 0) return ".";
    std::size_t root_end = 0;
    std::optional<std::string> device;
    bool absolute = false;
    const char code = path[0];
    if (len == 1) return code == '/' ? "\\" : std::string(path);
    if (is_sep(code)) {
        absolute = true;
        if (is_sep(path[1])) {
            const Unc u = match_unc(path);
            if (u.matched && (u.j == len || u.j != u.last)) {
                const std::string first_part(path.substr(2, u.first_end - 2));
                if (first_part == "." || first_part == "?") {
                    device = "\\\\" + first_part;
                    root_end = 4;
                    const std::ptrdiff_t colon = index_of(path, ':');
                    std::string_view possible;
                    if (static_cast<std::ptrdiff_t>(4) < colon + 1) possible = path.substr(4, static_cast<std::size_t>(colon + 1) - 4);
                    if (is_reserved_name(possible, static_cast<std::ptrdiff_t>(possible.size()) - 1)) {
                        device = "\\\\?\\" + std::string(possible);
                        root_end = 4 + possible.size();
                    }
                } else if (u.j == len) {
                    return "\\\\" + first_part + "\\" + std::string(path.substr(u.last)) + "\\";
                } else {
                    device = "\\\\" + first_part + "\\" + std::string(path.substr(u.last, u.j - u.last));
                    root_end = u.j;
                }
            }
        } else {
            root_end = 1;
        }
    } else {
        const std::ptrdiff_t colon = index_of(path, ':');
        if (colon > 0) {
            if (is_device_root(code) && colon == 1) {
                device = std::string(path.substr(0, 2));
                root_end = 2;
                if (len > 2 && is_sep(path[2])) {
                    absolute = true;
                    root_end = 3;
                }
            } else if (is_reserved_name(path, colon)) {
                device = std::string(path.substr(0, static_cast<std::size_t>(colon) + 1));
                root_end = static_cast<std::size_t>(colon) + 1;
            }
        }
    }

    std::string tail = root_end < len ? normalize_string(path.substr(root_end), !absolute, '\\', is_win_sep) : "";
    if (tail.empty() && !absolute) tail = ".";
    if (!tail.empty() && is_sep(path[len - 1])) tail += "\\";
    if (!absolute && !device && path.find(':') != std::string_view::npos) {
        // CVE-2024-36139: a relative result must not read as a drive path.
        if (tail.size() >= 2 && is_device_root(tail[0]) && tail[1] == ':') return ".\\" + tail;
        std::ptrdiff_t index = index_of(path, ':');
        do {
            if (index == static_cast<std::ptrdiff_t>(len) - 1 || is_sep(at(path, static_cast<std::size_t>(index) + 1)))
                return ".\\" + tail;
        } while ((index = index_of(path, ':', static_cast<std::size_t>(index) + 1)) != -1);
    }
    if (is_reserved_name(path, index_of(path, ':'))) return ".\\" + device.value_or("") + tail;
    if (!device) return absolute ? "\\" + tail : tail;
    return absolute ? *device + "\\" + tail : *device + tail;
}

std::string join(const std::vector<std::string>& args) {
    std::vector<std::string_view> parts;
    for (const auto& a : args)
        if (!a.empty()) parts.push_back(a);
    if (parts.empty()) return ".";
    const std::string_view first = parts[0];
    std::string joined;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) joined += '\\';
        joined += parts[i];
    }
    bool needs_replace = true;
    std::size_t slash_count = 0;
    if (is_sep(first[0])) {
        ++slash_count;
        if (first.size() > 1 && is_sep(first[1])) {
            ++slash_count;
            if (first.size() > 2) {
                if (is_sep(first[2])) ++slash_count;
                else needs_replace = false;  // a UNC path in the first part
            }
        }
    }
    if (needs_replace) {
        while (slash_count < joined.size() && is_sep(joined[slash_count])) ++slash_count;
        if (slash_count >= 2) joined = "\\" + joined.substr(slash_count);
    }
    // Reserved device names skip normalization (only '\\' splits here).
    std::size_t i = 0;
    while (i < joined.size()) {
        while (i < joined.size() && joined[i] == '\\') ++i;
        std::size_t e = i;
        while (e < joined.size() && joined[e] != '\\') ++e;
        if (e > i) {
            const std::string_view part(joined.data() + i, e - i);
            const std::ptrdiff_t colon = index_of(part, ':');
            if (colon != -1 && is_reserved_name(part, colon)) {
                for (char& c : joined)
                    if (c == '/') c = '\\';
                return joined;
            }
        }
        i = e;
    }
    return normalize(joined);
}

std::string resolve(const std::string& cwd, const std::vector<std::string>& args, const DriveCwdLookup& drive_cwd) {
    std::string resolved_device;
    std::string resolved_tail;
    bool resolved_absolute = false;

    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(args.size()) - 1; i >= -1; --i) {
        std::string path;
        if (i >= 0) {
            path = args[static_cast<std::size_t>(i)];
            if (path.empty()) continue;
        } else if (resolved_device.empty()) {
            path = cwd;
            if (args.empty() || (args.size() == 1 && (args[0].empty() || args[0] == ".") && is_sep(at(path, 0)))) {
                for (char& c : path)
                    if (c == '/') c = '\\';
                return path;
            }
        } else {
            std::string env = drive_cwd ? drive_cwd("=" + resolved_device) : std::string();
            path = !env.empty() ? env : cwd;
            const auto head = to_u16(path).substr(0, 2);
            if (lower16(head) != lower16(to_u16(resolved_device)) && unit_at(path, 2) == u'\\')
                path = resolved_device + "\\";
        }

        const std::size_t len = path.size();
        std::size_t root_end = 0;
        std::string device;
        bool absolute = false;
        const char code = path[0];
        if (len == 1) {
            if (is_sep(code)) {
                root_end = 1;
                absolute = true;
            }
        } else if (is_sep(code)) {
            absolute = true;
            if (is_sep(path[1])) {
                const Unc u = match_unc(path);
                if (u.matched && (u.j == len || u.j != u.last)) {
                    const std::string first_part = path.substr(2, u.first_end - 2);
                    if (first_part != "." && first_part != "?") {
                        device = "\\\\" + first_part + "\\" + path.substr(u.last, u.j - u.last);
                        root_end = u.j;
                    } else {
                        device = "\\\\" + first_part;
                        root_end = 4;
                    }
                }
            } else {
                root_end = 1;
            }
        } else if (is_device_root(code) && path[1] == ':') {
            device = path.substr(0, 2);
            root_end = 2;
            if (len > 2 && is_sep(path[2])) {
                absolute = true;
                root_end = 3;
            }
        }

        if (!device.empty()) {
            if (!resolved_device.empty()) {
                if (js_to_lower(device) != js_to_lower(resolved_device)) continue;
            } else {
                resolved_device = device;
            }
        }

        if (resolved_absolute) {
            if (!resolved_device.empty()) break;
        } else {
            resolved_tail = path.substr(std::min(root_end, len)) + "\\" + resolved_tail;
            resolved_absolute = absolute;
            if (absolute && !resolved_device.empty()) break;
        }
    }

    resolved_tail = normalize_string(resolved_tail, !resolved_absolute, '\\', is_win_sep);
    if (resolved_absolute) return resolved_device + "\\" + resolved_tail;
    const std::string out = resolved_device + resolved_tail;
    return out.empty() ? "." : out;
}

std::string dirname(std::string_view path) {
    const std::size_t len = path.size();
    if (len == 0) return ".";
    std::ptrdiff_t root_end = -1;
    std::size_t offset = 0;
    const char code = path[0];
    if (len == 1) return is_sep(code) ? std::string(path) : ".";
    if (is_sep(code)) {
        root_end = 1;
        offset = 1;
        if (is_sep(path[1])) {
            const Unc u = match_unc(path);
            if (u.matched) {
                if (u.j == len) return std::string(path);
                if (u.j != u.last) {
                    root_end = static_cast<std::ptrdiff_t>(u.j) + 1;
                    offset = u.j + 1;
                }
            }
        }
    } else if (is_device_root(code) && path[1] == ':') {
        root_end = len > 2 && is_sep(path[2]) ? 3 : 2;
        offset = static_cast<std::size_t>(root_end);
    }
    std::ptrdiff_t end = -1;
    bool matched_slash = true;
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(len) - 1; i >= static_cast<std::ptrdiff_t>(offset); --i) {
        if (is_sep(path[static_cast<std::size_t>(i)])) {
            if (!matched_slash) {
                end = i;
                break;
            }
        } else {
            matched_slash = false;
        }
    }
    if (end == -1) {
        if (root_end == -1) return ".";
        end = root_end;
    }
    return std::string(path.substr(0, std::min(static_cast<std::size_t>(end), len)));
}

std::string relative(const std::string& cwd, const std::string& from_in, const std::string& to_in,
                     const DriveCwdLookup& drive_cwd) {
    if (from_in == to_in) return "";
    const std::u16string from_orig = to_u16(resolve(cwd, {from_in}, drive_cwd));
    const std::u16string to_orig = to_u16(resolve(cwd, {to_in}, drive_cwd));
    if (from_orig == to_orig) return "";
    const std::u16string from = lower16(from_orig);
    const std::u16string to = lower16(to_orig);
    if (from == to) return "";

    if (from_orig.size() != from.size() || to_orig.size() != to.size()) {
        auto split = [](const std::u16string& s) {
            std::vector<std::u16string> out;
            std::size_t start = 0;
            while (true) {
                const auto k = s.find(u'\\', start);
                out.push_back(s.substr(start, k == std::u16string::npos ? std::u16string::npos : k - start));
                if (k == std::u16string::npos) break;
                start = k + 1;
            }
            if (out.back().empty()) out.pop_back();
            return out;
        };
        const auto from_split = split(from_orig);
        const auto to_split = split(to_orig);
        const std::size_t from_len = from_split.size(), to_len = to_split.size();
        const std::size_t length = std::min(from_len, to_len);
        std::size_t i = 0;
        for (; i < length; ++i)
            if (lower16(from_split[i]) != lower16(to_split[i])) break;
        auto join_from = [&](std::size_t k) {
            std::u16string out;
            for (std::size_t m = k; m < to_split.size(); ++m) {
                if (m > k) out += u'\\';
                out += to_split[m];
            }
            return out;
        };
        std::u16string out;
        if (i == 0) return from_u16(to_orig);
        if (i == length) {
            if (to_len > length) return from_u16(join_from(i));
            if (from_len > length) {
                for (std::size_t m = 0; m + 1 + i < from_len; ++m) out += u"..\\";
                return from_u16(out + u"..");
            }
            return "";
        }
        for (std::size_t m = i; m < from_len; ++m) out += u"..\\";
        return from_u16(out + join_from(i));
    }

    std::size_t from_start = 0;
    while (from_start < from.size() && from[from_start] == u'\\') ++from_start;
    std::size_t from_end = from.size();
    while (from_end > from_start + 1 && from[from_end - 1] == u'\\') --from_end;
    const std::size_t from_len = from_end - from_start;

    std::size_t to_start = 0;
    while (to_start < to.size() && to[to_start] == u'\\') ++to_start;
    std::size_t to_end = to.size();
    while (to_end > to_start + 1 && to[to_end - 1] == u'\\') --to_end;
    const std::size_t to_len = to_end - to_start;

    const std::size_t length = std::min(from_len, to_len);
    std::ptrdiff_t last_common_sep = -1;
    std::size_t i = 0;
    for (; i < length; ++i) {
        const char16_t fc = from[from_start + i];
        if (fc != to[to_start + i]) break;
        if (fc == u'\\') last_common_sep = static_cast<std::ptrdiff_t>(i);
    }
    auto unit = [](const std::u16string& s, std::size_t k) -> char16_t { return k < s.size() ? s[k] : 0; };
    if (i != length) {
        if (last_common_sep == -1) return from_u16(to_orig);
    } else {
        if (to_len > length) {
            if (unit(to, to_start + i) == u'\\') return from_u16(to_orig.substr(to_start + i + 1));
            if (i == 2) return from_u16(to_orig.substr(to_start + i));
        }
        if (from_len > length) {
            if (unit(from, from_start + i) == u'\\') last_common_sep = static_cast<std::ptrdiff_t>(i);
            else if (i == 2) last_common_sep = 3;
        }
        if (last_common_sep == -1) last_common_sep = 0;
    }

    std::u16string out;
    for (std::size_t k = from_start + static_cast<std::size_t>(last_common_sep) + 1; k <= from_end; ++k) {
        if (k == from_end || from[k] == u'\\') out += out.empty() ? u".." : u"\\..";
    }
    to_start += static_cast<std::size_t>(last_common_sep);
    auto slice = [&](std::size_t a, std::size_t b) {
        a = std::min(a, to_orig.size());
        b = std::min(b, to_orig.size());
        return a < b ? to_orig.substr(a, b - a) : std::u16string();
    };
    if (!out.empty()) return from_u16(out + slice(to_start, to_end));
    if (unit(to_orig, to_start) == u'\\') ++to_start;
    return from_u16(slice(to_start, to_end));
}

}  // namespace win32

namespace native {
#ifdef _WIN32
const char sep = '\\';
namespace {
std::string drive_cwd(const std::string& key) { return platform::getenv_utf8(key).value_or(""); }
}  // namespace
bool is_absolute(std::string_view p) { return win32::is_absolute(p); }
std::string normalize(std::string_view p) { return win32::normalize(p); }
std::string join(const std::vector<std::string>& parts) { return win32::join(parts); }
std::string resolve(const std::string& cwd, const std::vector<std::string>& parts) {
    return win32::resolve(cwd, parts, drive_cwd);
}
std::string dirname(std::string_view p) { return win32::dirname(p); }
std::string relative(const std::string& cwd, const std::string& from, const std::string& to) {
    return win32::relative(cwd, from, to, drive_cwd);
}
#else
const char sep = '/';
bool is_absolute(std::string_view p) { return node_path::is_absolute(p); }
std::string normalize(std::string_view p) { return node_path::normalize(p); }
std::string join(const std::vector<std::string>& parts) { return node_path::join(parts); }
std::string resolve(const std::string& cwd, const std::vector<std::string>& parts) {
    return node_path::resolve(cwd, parts);
}
std::string dirname(std::string_view p) { return node_path::dirname(p); }
std::string relative(const std::string& cwd, const std::string& from, const std::string& to) {
    return node_path::relative(cwd, from, to);
}
#endif
}  // namespace native

namespace {
// path.basename / path.extname share one walk for both flavours: `start` skips
// a win32 drive prefix, `is_sep` is '/' (posix) or '/' and '\\' (win32).
template <class IsSep>
std::string basename_impl(std::string_view path, std::string_view suffix, std::size_t start0, IsSep is_sep) {
    std::ptrdiff_t start = static_cast<std::ptrdiff_t>(start0);
    std::ptrdiff_t end = -1;
    bool matched_slash = true;
    const std::ptrdiff_t n = static_cast<std::ptrdiff_t>(path.size());
    if (!suffix.empty() && suffix.size() <= path.size()) {
        if (suffix == path) return "";
        std::ptrdiff_t ext_idx = static_cast<std::ptrdiff_t>(suffix.size()) - 1;
        std::ptrdiff_t first_non_slash_end = -1;
        for (std::ptrdiff_t i = n - 1; i >= static_cast<std::ptrdiff_t>(start0); --i) {
            const char c = path[static_cast<std::size_t>(i)];
            if (is_sep(c)) {
                if (!matched_slash) {
                    start = i + 1;
                    break;
                }
            } else {
                if (first_non_slash_end == -1) {
                    matched_slash = false;
                    first_non_slash_end = i + 1;
                }
                if (ext_idx >= 0) {
                    if (c == suffix[static_cast<std::size_t>(ext_idx)]) {
                        if (--ext_idx == -1) end = i;
                    } else {
                        ext_idx = -1;
                        end = first_non_slash_end;
                    }
                }
            }
        }
        if (start == end) end = first_non_slash_end;
        else if (end == -1) end = n;
        if (end < start) return "";
        return std::string(path.substr(static_cast<std::size_t>(start), static_cast<std::size_t>(end - start)));
    }
    for (std::ptrdiff_t i = n - 1; i >= static_cast<std::ptrdiff_t>(start0); --i) {
        if (is_sep(path[static_cast<std::size_t>(i)])) {
            if (!matched_slash) {
                start = i + 1;
                break;
            }
        } else if (end == -1) {
            matched_slash = false;
            end = i + 1;
        }
    }
    if (end == -1) return "";
    return std::string(path.substr(static_cast<std::size_t>(start), static_cast<std::size_t>(end - start)));
}

template <class IsSep>
std::string extname_impl(std::string_view path, std::size_t start0, IsSep is_sep) {
    std::ptrdiff_t start_dot = -1;
    std::ptrdiff_t start_part = static_cast<std::ptrdiff_t>(start0);
    std::ptrdiff_t end = -1;
    bool matched_slash = true;
    int pre_dot_state = 0;
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(path.size()) - 1; i >= static_cast<std::ptrdiff_t>(start0); --i) {
        const char c = path[static_cast<std::size_t>(i)];
        if (is_sep(c)) {
            if (!matched_slash) {
                start_part = i + 1;
                break;
            }
            continue;
        }
        if (end == -1) {
            matched_slash = false;
            end = i + 1;
        }
        if (c == '.') {
            if (start_dot == -1) start_dot = i;
            else if (pre_dot_state != 1) pre_dot_state = 1;
        } else if (start_dot != -1) {
            pre_dot_state = -1;
        }
    }
    if (start_dot == -1 || end == -1 || pre_dot_state == 0 ||
        (pre_dot_state == 1 && start_dot == end - 1 && start_dot == start_part + 1))
        return "";
    return std::string(path.substr(static_cast<std::size_t>(start_dot), static_cast<std::size_t>(end - start_dot)));
}

std::size_t win_drive_skip(std::string_view p) {
    if (p.size() >= 2 && p[1] == ':') {
        const char c = p[0];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return 2;
    }
    return 0;
}
}  // namespace

std::string basename(std::string_view p, std::string_view suffix) {
    return basename_impl(p, suffix, 0, [](char c) { return c == '/'; });
}
std::string extname(std::string_view p) {
    return extname_impl(p, 0, [](char c) { return c == '/'; });
}
namespace win32 {
std::string basename(std::string_view p, std::string_view suffix) {
    return basename_impl(p, suffix, win_drive_skip(p), [](char c) { return c == '/' || c == '\\'; });
}
std::string extname(std::string_view p) {
    return extname_impl(p, win_drive_skip(p), [](char c) { return c == '/' || c == '\\'; });
}
}  // namespace win32
namespace native {
#ifdef _WIN32
std::string basename(std::string_view p, std::string_view suffix) { return win32::basename(p, suffix); }
std::string extname(std::string_view p) { return win32::extname(p); }
#else
std::string basename(std::string_view p, std::string_view suffix) { return node_path::basename(p, suffix); }
std::string extname(std::string_view p) { return node_path::extname(p); }
#endif
}  // namespace native

}  // namespace lictor::node_path
