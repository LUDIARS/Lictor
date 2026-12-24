// Domain: session-artifact-relay
// src/send-file-relay.ts
#include "lictor/send_file_relay.hpp"

#include <regex>

#include "lictor/hooks.hpp"

namespace lictor {

namespace {

bool is_sep(char c) { return c == '/' || c == '\\'; }

// Separators of both OSes, since hook and sidecar may run on different ones.
std::string base_name(const std::string& file) {
    if (!file.empty() && is_sep(file.back())) return "unnamed file";
    std::string last;
    std::string cur;
    for (char c : file) {
        if (is_sep(c)) {
            if (!cur.empty()) last = cur;
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) last = cur;
    const bool drive = last.size() == 2 && last[1] == ':' &&
                       ((last[0] >= 'A' && last[0] <= 'Z') || (last[0] >= 'a' && last[0] <= 'z'));
    return !last.empty() && !drive ? last : "unnamed file";
}

std::string truncate(const std::string& value, std::size_t max) {
    return str::utf16_length(value) <= max ? value : str::slice_units(value, max - 1) + "…";
}

std::string names(const SendFileRelayInput& relay, const char* sep) {
    std::vector<std::string> out;
    for (const auto& f : relay.files) out.push_back(base_name(f));
    return str::join(out, sep);
}

}  // namespace

std::optional<SendFileRelayInput> parse_send_file_relay(const Json& input) {
    const auto relay = extract_send_file_relay(input);
    if (!relay) return std::nullopt;
    SendFileRelayInput out;
    for (const Json& f : relay->at("files").items()) out.files.push_back(f.as_string());
    if (const Json* c = relay->find("caption"); c && c->is_string()) out.caption = c->as_string();
    return out;
}

std::string build_send_file_text(const SendFileRelayInput& relay) {
    const std::string list = names(relay, " / ");
    const std::string body = relay.caption && !relay.caption->empty() ? *relay.caption + "\n" + list : list;
    return truncate(body, 2000);
}

std::string build_send_file_fallback_text(const SendFileRelayInput& relay, const std::string& reason) {
    const std::string head = relay.caption && !relay.caption->empty() ? *relay.caption + "\n" : "";
    const std::string body = head + "添付を Discord へ送れませんでした (" + reason + ")。対象ファイル:\n" + names(relay, "\n");
    return truncate(body, 2000);
}

std::string describe_send_file_relay_failure(std::string_view error_message) {
    static const std::regex re(R"(\bHTTP\s+(\d{3})\b)", std::regex::ECMAScript | std::regex::icase);
    std::smatch m;
    const std::string msg(error_message);
    if (std::regex_search(msg, m, re)) return "attachment relay failed (HTTP " + m[1].str() + ")";
    return "attachment relay failed";
}

}  // namespace lictor
