// Domain: session-artifact-relay
// src/send-file-relay.ts
#include "lictor/send_file_relay.hpp"

#include <regex>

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

// /[\\/]$/ , /(^|[\\/])\.\.([\\/]|$)/ , /^\/(?!\/)/ , /^[A-Za-z]:[\\/]/
bool is_absolute_file_path(const std::string& p) {
    auto sep = [](char c) { return c == '/' || c == '\\'; };
    if (!p.empty() && sep(p.back())) return false;
    for (std::size_t i = 0; i + 1 < p.size() + 0; ++i) {
        if (p[i] == '.' && p[i + 1] == '.' && (i == 0 || sep(p[i - 1])) &&
            (i + 2 == p.size() || sep(p[i + 2]))) {
            return false;
        }
    }
    if (p.size() >= 1 && p[0] == '/' && !(p.size() >= 2 && p[1] == '/')) return true;
    return p.size() >= 3 && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':' &&
           sep(p[2]);
}

}  // namespace

std::optional<Json> extract_send_file_relay(const Json& input) {
    if (!input.is_object() && !input.is_array()) return std::nullopt;
    const Json* tool = input.find("tool_name");
    if (!tool || !tool->is_string() || tool->as_string() != "SendUserFile") return std::nullopt;
    const Json* tool_input = input.find("tool_input");
    if (!tool_input || !(tool_input->is_object() || tool_input->is_array())) return std::nullopt;
    const Json* files = tool_input->find("files");
    if (!files || !files->is_array()) return std::nullopt;
    Json paths = Json::array();
    std::size_t count = 0;
    for (const Json& f : files->items()) {
        if (!f.is_string() || !is_absolute_file_path(f.as_string())) continue;
        if (count++ < kMaxRelayFiles) paths.push_back(f);
    }
    if (count == 0) return std::nullopt;
    Json relay = Json::object({{"files", paths}});
    const Json* caption = tool_input->find("caption");
    if (caption && caption->is_string() && !caption->as_string().empty()) relay.set("caption", *caption);
    return relay;
}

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
