#include "lictor/node_path.hpp"

namespace lictor::node_path {
namespace {

// normalizeString from lib/path.js (posix, separator '/').
std::string normalize_string(std::string_view path, bool allow_above_root) {
    std::string res;
    int last_segment_length = 0;
    long last_slash = -1;
    int dots = 0;
    char code = 0;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        if (i < path.size()) code = path[i];
        else if (code == '/') break;
        else code = '/';
        if (code == '/') {
            if (last_slash == static_cast<long>(i) - 1 || dots == 1) {
                // noop
            } else if (dots == 2) {
                if (res.size() < 2 || last_segment_length != 2 || res[res.size() - 1] != '.' ||
                    res[res.size() - 2] != '.') {
                    if (res.size() > 2) {
                        const auto idx = res.rfind('/');
                        if (idx == std::string::npos) {
                            res.clear();
                            last_segment_length = 0;
                        } else {
                            res.resize(idx);
                            const auto prev = res.rfind('/');
                            last_segment_length = prev == std::string::npos
                                ? static_cast<int>(res.size())
                                : static_cast<int>(res.size() - 1 - prev);
                        }
                        last_slash = static_cast<long>(i);
                        dots = 0;
                        continue;
                    } else if (!res.empty()) {
                        res.clear();
                        last_segment_length = 0;
                        last_slash = static_cast<long>(i);
                        dots = 0;
                        continue;
                    }
                }
                if (allow_above_root) {
                    res += res.empty() ? ".." : "/..";
                    last_segment_length = 2;
                }
            } else {
                const std::string seg(path.substr(static_cast<std::size_t>(last_slash + 1), i - static_cast<std::size_t>(last_slash + 1)));
                if (!res.empty()) res += "/" + seg;
                else res = seg;
                last_segment_length = static_cast<int>(i - static_cast<std::size_t>(last_slash) - 1);
            }
            last_slash = static_cast<long>(i);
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
    for (long i = static_cast<long>(parts.size()) - 1; i >= -1 && !abs; --i) {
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
    long end = -1;
    bool matched_slash = true;
    for (long i = static_cast<long>(p.size()) - 1; i >= 1; --i) {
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

}  // namespace lictor::node_path
