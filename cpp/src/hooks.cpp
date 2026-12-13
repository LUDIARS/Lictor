#include "lictor/hooks.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "portus/net.hpp"

namespace lictor {

using portus::Json;

namespace {

bool is_js_space_ascii_or_common(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

std::optional<Json> parse_json(std::string_view text) {
    try {
        return Json::parse(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool is_integer(double v) { return std::isfinite(v) && std::floor(v) == v; }

// Number.isInteger(port) && port > 0 && port <= 65535
std::optional<int> strict_port(std::optional<double> port) {
    if (!port || !is_integer(*port) || *port <= 0 || *port > 65535) return std::nullopt;
    return static_cast<int>(*port);
}

// Number.isFinite(port) && port > 0, then Node's validatePort. A value that
// passes the first test and fails the second made the TS hook exit 1; the
// port treats it as "no sidecar" (exit 0, nothing sent).
std::optional<int> loose_port(std::optional<double> port) { return strict_port(port); }

// JSON.stringify drops keys whose value is undefined; copy only keys present.
void copy_if_present(Json& out, const Json& in, std::string_view from, std::string to = "") {
    if (const Json* v = in.find(from)) out.set(to.empty() ? std::string(from) : to, *v);
}

std::string read_all_stdin(std::size_t cap, bool& too_large) {
    std::string out;
    char buf[8192];
    too_large = false;
    for (;;) {
        const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
        if (n <= 0) break;
        if (out.size() + static_cast<std::size_t>(n) > cap) {
            too_large = true;  // keep draining so the writer never sees EPIPE
            continue;
        }
        out.append(buf, static_cast<std::size_t>(n));
    }
    return out;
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

std::optional<double> js_number_from_env(const char* value) {
    if (!value || !*value) return std::nullopt;
    std::string_view s(value);
    while (!s.empty() && is_js_space_ascii_or_common(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && is_js_space_ascii_or_common(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.empty()) return 0.0;
    if (s.size() > 2 && s[0] == '0') {
        int base = 0;
        const char p = s[1];
        if (p == 'x' || p == 'X') base = 16;
        if (p == 'o' || p == 'O') base = 8;
        if (p == 'b' || p == 'B') base = 2;
        if (base) {
            double v = 0;
            for (char c : s.substr(2)) {
                int d = -1;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                if (d < 0 || d >= base) return std::nullopt;
                v = v * base + d;
            }
            return v;
        }
    }
    // StrDecimalLiteral: [+-] (Infinity | digits[.digits][e[+-]digits] | .digits[e..])
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') neg = s[i++] == '-';
    if (s.substr(i) == "Infinity") return neg ? -HUGE_VAL : HUGE_VAL;
    const std::size_t start = i;
    std::size_t int_digits = 0, frac_digits = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i, ++int_digits;
    if (i < s.size() && s[i] == '.') {
        ++i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i, ++frac_digits;
    }
    if (int_digits + frac_digits == 0) return std::nullopt;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        std::size_t exp_digits = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i, ++exp_digits;
        if (exp_digits == 0) return std::nullopt;
    }
    if (i != s.size()) return std::nullopt;
    const std::string digits(s.substr(start));
    const double v = std::strtod(digits.c_str(), nullptr);
    return neg ? -v : v;
}

std::optional<HookPost> plan_permission_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = parse_json(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const Json* tool = input->find("tool_name");
    const auto p = strict_port(port);
    if (!tool || !tool->is_string() || !p) return std::nullopt;
    Json body = Json::object();
    copy_if_present(body, *input, "tool_name");
    copy_if_present(body, *input, "tool_input");
    copy_if_present(body, *input, "permission_mode");
    copy_if_present(body, *input, "guard_result");
    return HookPost{"/v1/internal/permission-check", std::move(body), 3000, *p};
}

std::optional<HookPost> plan_notification_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = parse_json(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const auto p = loose_port(port);
    if (!p) return std::nullopt;
    Json body = Json::object();
    copy_if_present(body, *input, "message");
    copy_if_present(body, *input, "cwd");
    copy_if_present(body, *input, "session_id", "claude_session_id");
    return HookPost{"/v1/internal/notification", std::move(body), 3000, *p};
}

std::optional<HookPost> plan_ask_question_hook(std::string_view stdin_bytes, std::optional<double> port) {
    const auto input = parse_json(stdin_bytes);
    if (!input || !input->is_object()) return std::nullopt;
    const Json* tool = input->find("tool_name");
    const auto p = loose_port(port);
    if (!tool || !tool->is_string() || tool->as_string() != "AskUserQuestion" || !p) return std::nullopt;
    const Json* tool_input = input->find("tool_input");
    if (!tool_input || !tool_input->is_object()) return std::nullopt;
    const Json* questions = tool_input->find("questions");
    if (!questions || !questions->is_array() || questions->items().empty()) return std::nullopt;
    return HookPost{"/v1/internal/ask-question", Json::object({{"questions", *questions}}), 4000, *p};
}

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
        if (count++ < 10) paths.push_back(f);
    }
    if (count == 0) return std::nullopt;
    Json relay = Json::object({{"files", paths}});
    const Json* caption = tool_input->find("caption");
    if (caption && caption->is_string() && !caption->as_string().empty()) relay.set("caption", *caption);
    return relay;
}

std::optional<HookPost> plan_send_file_hook(std::string_view stdin_bytes, std::optional<double> port) {
    if (stdin_bytes.size() > kSendFileMaxStdin) return std::nullopt;
    const auto input = parse_json(stdin_bytes);
    if (!input) return std::nullopt;
    auto relay = extract_send_file_relay(*input);
    const auto p = strict_port(port);
    if (!relay || !p) return std::nullopt;
    return HookPost{"/v1/internal/send-file", std::move(*relay), 15000, *p};
}

bool read_disabled_flag(std::string_view response_body) {
    const auto parsed = parse_json(response_body);
    if (!parsed || !parsed->is_object()) return false;
    const Json* flag = parsed->find("ask_user_question_disabled");
    return flag && flag->is_bool() && flag->as_bool();
}

std::string ask_question_deny_decision() {
    return Json::object(
               {{"hookSpecificOutput",
                 Json::object(
                     {{"hookEventName", "PreToolUse"},
                      {"permissionDecision", "deny"},
                      {"permissionDecisionReason",
                       "このセッションでは AskUserQuestion の対話 picker は使えません "
                       "(Lictor のリレー越しには回答できないため)。"
                       "あなたの質問は Lictor が既に Concordia 経由でユーザへ送信済みです。"
                       "同じ内容を ask マーカーで聞き直さないでください。"
                       "回答は通常のユーザメッセージとして届くので、ここでターンを終えて待ってください。"}})}})
        .dump();
}

std::optional<int> run_hook(std::string_view name) {
    using Planner = std::optional<HookPost> (*)(std::string_view, std::optional<double>);
    Planner plan = nullptr;
    std::size_t cap = 256 * 1024 * 1024;  // TS read unbounded; keep a sane ceiling
    if (name == "permission-hook") plan = plan_permission_hook;
    else if (name == "notification-hook") plan = plan_notification_hook;
    else if (name == "ask-question-hook") plan = plan_ask_question_hook;
    else if (name == "send-file-hook") { plan = plan_send_file_hook; cap = kSendFileMaxStdin; }
    else return std::nullopt;

    try {
        bool too_large = false;
        const std::string in = read_all_stdin(cap, too_large);
        if (too_large) return 0;
        const auto post = plan(in, js_number_from_env(std::getenv("LICTOR_PORT")));
        if (!post) return 0;
        portus::FetchRequest req;
        req.method = "POST";
        req.headers.push_back({"content-type", "application/json"});
        req.body = post->body.dump();
        req.timeout_ms = post->timeout_ms;
        req.max_response_bytes = 1024 * 1024;
        std::string response;
        try {
            response = portus::fetch("http://127.0.0.1:" + std::to_string(post->port) + post->path, req).body;
        } catch (const std::exception&) {
            return 0;  // sidecar unreachable or slow: fail open
        }
        if (name == "ask-question-hook" && read_disabled_flag(response)) {
            const std::string out = ask_question_deny_decision();
            std::fwrite(out.data(), 1, out.size(), stdout);
            std::fflush(stdout);
        }
    } catch (...) {
        // Hooks never block a tool call.
    }
    return 0;
}

}  // namespace lictor
