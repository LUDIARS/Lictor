// Domain: transcript-observation
// src/agy-pty.ts
#include "lictor/agy_pty.hpp"

#include <algorithm>
#include <filesystem>
#include <random>
#include <regex>
#include <stdexcept>
#include <system_error>

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

// mkdtempSync(prefix): prefix + 6 random characters.
std::string make_temp_dir(const std::string& prefix) {
    static constexpr char kChars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::random_device rd;
    std::uniform_int_distribution<int> pick(0, 61);
    for (int attempt = 0; attempt < 100; ++attempt) {
        std::string path = prefix;
        for (int i = 0; i < 6; ++i) path += kChars[pick(rd)];
        std::error_code ec;
        if (std::filesystem::create_directory(platform::to_fs_path(path), ec)) {
#ifndef _WIN32
            std::filesystem::permissions(platform::to_fs_path(path), std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::replace, ec);
#endif
            return path;
        }
        if (ec && ec != std::errc::file_exists) throw std::runtime_error("mkdtemp failed: " + prefix + ": " + ec.message());
    }
    throw std::runtime_error("mkdtemp failed: " + prefix);
}

std::u16string to_u16(const std::string& utf8) {
    std::u16string out;
    for (const char32_t cp : decode_utf8_lossy(utf8)) {
        if (cp > 0xFFFF) {
            const char32_t v = cp - 0x10000;
            out += static_cast<char16_t>(0xD800 + (v >> 10));
            out += static_cast<char16_t>(0xDC00 + (v & 0x3FF));
        } else {
            out += static_cast<char16_t>(cp);
        }
    }
    return out;
}

int hex_value(char16_t c) {
    if (c >= u'0' && c <= u'9') return c - u'0';
    if (c >= u'a' && c <= u'f') return c - u'a' + 10;
    if (c >= u'A' && c <= u'F') return c - u'A' + 10;
    return -1;
}

// application/x-www-form-urlencoded parsing of one name or value ('+' -> ' ',
// percent-decoding). Only compared against ASCII values, so non-ASCII text
// stays as raw units.
std::u16string form_decode(std::u16string_view s) {
    std::string bytes;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char16_t c = s[i];
        if (c == u'+') {
            bytes += ' ';
        } else if (c == u'%' && i + 2 < s.size() && hex_value(s[i + 1]) >= 0 &&
                   hex_value(s[i + 2]) >= 0) {
            bytes += static_cast<char>(hex_value(s[i + 1]) * 16 + hex_value(s[i + 2]));
            i += 2;
        } else if (c < 0x80) {
            bytes += static_cast<char>(c);
        } else {
            bytes += '\x01';  // a non-ASCII unit never equals an ASCII state / name
        }
    }
    return to_u16(bytes);
}

struct Params {
    std::vector<std::pair<std::u16string, std::u16string>> entries;
    std::optional<std::u16string> get(std::u16string_view name) const {
        for (const auto& [k, v] : entries)
            if (k == name) return v;
        return std::nullopt;
    }
    bool has(std::u16string_view name) const { return get(name).has_value(); }
};

// new URLSearchParams(text.replaceAll(":", "&"))
Params parse_params(std::u16string_view text) {
    Params p;
    if (!text.empty() && text.front() == u'?') text.remove_prefix(1);
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = start;
        while (end < text.size() && text[end] != u':' && text[end] != u'&') ++end;
        const std::u16string_view seg = text.substr(start, end - start);
        if (!seg.empty()) {
            const std::size_t eq = seg.find(u'=');
            if (eq == std::u16string_view::npos) p.entries.emplace_back(form_decode(seg), u"");
            else p.entries.emplace_back(form_decode(seg.substr(0, eq)), form_decode(seg.substr(eq + 1)));
        }
        if (end >= text.size()) break;
        start = end + 1;
    }
    return p;
}

constexpr std::u16string_view kOscPrefix = u"\x1b]7501;";

}  // namespace

void AgyLaunch::dispose() const {
    std::error_code ec;
    std::filesystem::remove(platform::to_fs_path(log_path), ec);  // no log on failed spawn, or CLI still closing
    std::filesystem::remove(platform::to_fs_path(dir), ec);       // rmdir: the process may still be closing its log
}

std::optional<AgyLaunch> prepare_agy_launch(std::vector<std::string>& args, proc::Env& env) {
    static const std::regex log_flag("^--?log-file(?:=|$)", std::regex::ECMAScript);
    const auto separator = std::find(args.begin(), args.end(), "--");
    for (auto it = args.begin(); it != separator; ++it)
        if (std::regex_search(*it, log_flag)) return std::nullopt;

    const std::string dir = make_temp_dir(node_path::native::join({fsx::tmp_dir(), "lictor-agy-"}));
    const std::string log_path = node_path::native::join({dir, "agy.log"});
    args.insert(args.begin(), "--log-file=" + log_path);
    if (!env.contains("AGY_CLI_OSC7501")) env["AGY_CLI_OSC7501"] = "on";
    if (!env.contains("AGY_CLI_OSC7501_MESSAGES")) env["AGY_CLI_OSC7501_MESSAGES"] = "brief";
    return AgyLaunch{log_path, rt::now_ms(), dir};
}

void AgyTerminalStatus::push(const std::string& data, const std::function<void(const AgyTerminalState&)>& on_state) {
    const std::u16string input = remainder_ + to_u16(data);
    std::size_t consumed = 0;
    // /\x1b\]7501;([^\x1b\x07]{0,256})(?:\x07|\x1b\\)/g
    std::size_t pos = 0;
    while ((pos = input.find(kOscPrefix, pos)) != std::u16string::npos) {
        const std::size_t body = pos + kOscPrefix.size();
        std::size_t end = body;
        while (end < input.size() && end - body < 256 && input[end] != 0x1b && input[end] != 0x07) ++end;
        std::size_t match_end = 0;
        if (end < input.size() && input[end] == 0x07) match_end = end + 1;
        else if (end + 1 < input.size() && input[end] == 0x1b && input[end + 1] == u'\\') match_end = end + 2;
        if (!match_end) {
            ++pos;
            continue;
        }
        consumed = match_end;
        pos = match_end;
        const Params properties = parse_params(std::u16string_view(input).substr(body, end - body));
        if (properties.has(u"id")) continue;  // The primary PTY state has no subagent id.
        const auto state = properties.get(u"state");
        if (!state) continue;
        for (const char* s : {"working", "done", "error", "idle", "blocked"}) {
            if (*state == to_u16(s)) {
                on_state(s);
                break;
            }
        }
    }
    const std::size_t from = std::max<std::size_t>(consumed, input.size() > 270 ? input.size() - 270 : 0);
    const std::u16string suffix = input.substr(from);
    const std::size_t start = suffix.rfind(kOscPrefix);
    const std::size_t keep = kOscPrefix.size() - 1;
    remainder_ = start != std::u16string::npos ? suffix.substr(start)
                                               : suffix.substr(suffix.size() > keep ? suffix.size() - keep : 0);
}

}  // namespace lictor
