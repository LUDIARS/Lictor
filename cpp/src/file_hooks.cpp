#include "lictor/file_hooks.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <pwd.h>
#include <sstream>
#include <unistd.h>

#include "lictor/js_json.hpp"
#include "lictor/node_path.hpp"
#include "lictor/text.hpp"
#include "portus/json.hpp"

namespace lictor {

namespace fs = std::filesystem;
using portus::Json;

namespace {

std::optional<std::string> trimmed_env(const EnvLookup& env, const char* key) {
    const auto v = env(key);
    if (!v) return std::nullopt;
    std::string t = js_trim_utf8(*v);
    if (t.empty()) return std::nullopt;
    return t;
}

std::string current_dir() {
    std::error_code ec;
    const auto p = fs::current_path(ec);
    return ec ? std::string(".") : p.string();
}

std::string home_dir() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;  // os.homedir()
    if (const passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_dir) return pw->pw_dir;
    return "";
}

bool exists(const std::string& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

bool is_directory(const std::string& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);  // statSync follows links
}

void write_text_file(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("open failed: " + path);
    f << text;
    if (!f) throw std::runtime_error("write failed: " + path);
}

std::optional<std::string> read_text_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::optional<Json> parse_json(const std::string& raw) {
    try {
        return Json::parse(raw);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Buffer.from(s, "base64url"): input already matches [A-Za-z0-9_-]+.
std::string base64url_decode(const std::string& in) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        return c == '-' ? 62 : 63;
    };
    std::string out;
    int acc = 0, bits = 0;
    for (char c : in) {
        acc = (acc << 6) | val(c);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

bool is_valid_claude_session_id(const std::string& v) {
    if (v.empty() || v.size() > 128) return false;
    auto alnum = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!alnum(v[0])) return false;
    return std::all_of(v.begin() + 1, v.end(), [&](char c) { return alnum(c) || c == '_' || c == '-'; });
}

// /^\d{13}-\d+-\d+\.json$/
bool is_mail_file(const std::string& name) {
    const std::string suffix = ".json";
    if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    const std::string stem = name.substr(0, name.size() - suffix.size());
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;) {
        const auto dash = stem.find('-', start);
        parts.push_back(stem.substr(start, dash == std::string::npos ? std::string::npos : dash - start));
        if (dash == std::string::npos) break;
        start = dash + 1;
    }
    if (parts.size() != 3 || parts[0].size() != 13) return false;
    return std::all_of(parts.begin(), parts.end(), [](const std::string& p) {
        return !p.empty() && std::all_of(p.begin(), p.end(), [](char c) { return c >= '0' && c <= '9'; });
    });
}

std::vector<std::string> mail_files(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (is_mail_file(name)) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// path.relative based isInsideDirectory (src/session-dir.ts).
bool is_inside_directory(const std::string& path, const std::string& parent, const std::string& cwd) {
    const std::string rel = node_path::relative(cwd, parent, path);
    return rel.empty() || (!node_path::is_absolute(rel) && rel != ".." && rel.rfind("../", 0) != 0);
}

std::string real_path(const std::string& p, const std::string& cwd) {
    std::error_code ec;
    const auto r = fs::canonical(p, ec);
    return ec ? node_path::resolve(cwd, {p}) : r.string();
}

std::optional<std::string> workspace_root_from_cwd(const std::string& start) {
    std::string dir = start;
    while (!dir.empty()) {
        const std::string cand = node_path::join({dir, ".claude/hooks/harness-guard.mjs"});
        if (exists(cand)) return node_path::dirname(node_path::dirname(node_path::dirname(cand)));
        const std::string parent = node_path::dirname(dir);
        if (parent == dir) break;
        dir = parent;
    }
    return std::nullopt;
}

struct Mail {
    std::string text;
    std::optional<std::string> source;
    std::string received_at;
    std::optional<double> dropped_before;
};

std::optional<Mail> parse_mail(const std::string& raw) {
    const auto v = parse_json(raw);
    if (!v || !(v->is_object() || v->is_array())) return std::nullopt;
    const Json* text = v->find("text");
    const Json* at = v->find("received_at");
    if (!text || !text->is_string() || !at || !at->is_string()) return std::nullopt;
    Mail m{text->as_string(), std::nullopt, at->as_string(), std::nullopt};
    if (const Json* s = v->find("source"); s && s->is_string()) m.source = s->as_string();
    if (const Json* d = v->find("dropped_before"); d && d->is_number()) {
        const double n = d->as_number();
        if (std::floor(n) == n && std::fabs(n) <= 9007199254740991.0) m.dropped_before = n;
    }
    return m;
}

}  // namespace

EnvLookup process_env() {
    return [](const char* key) -> std::optional<std::string> {
        const char* v = std::getenv(key);
        return v ? std::optional<std::string>(v) : std::nullopt;
    };
}

std::optional<std::string> decode_state_dir_argument(const std::vector<std::string>& args) {
    const auto it = std::find(args.begin(), args.end(), "--state-dir-b64");
    if (it == args.end()) return std::nullopt;
    const std::string encoded = (it + 1) != args.end() ? *(it + 1) : "";
    if (encoded.empty()) return std::nullopt;
    for (char c : encoded) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return std::nullopt;
    }
    const std::string decoded = encode_utf8(decode_utf8_lossy(base64url_decode(encoded)));
    if (decoded.empty()) return std::nullopt;
    return decoded;
}

std::string resolve_active_repos_dir(const EnvLookup& env, const std::string& cwd) {
    if (auto v = trimmed_env(env, "LICTOR_ACTIVE_REPOS_DIR")) return *v;
    if (auto v = trimmed_env(env, "CLAUDE_PROJECT_DIR")) return node_path::join({*v, ".claude", "state"});
    if (auto v = trimmed_env(env, "LUDIARS_ROOT")) return node_path::join({*v, ".claude", "state"});
    return node_path::join({cwd, ".claude", "state"});
}

void record_session_id_payload(const std::string& raw, const std::vector<std::string>& args, const EnvLookup& env,
                               const std::string& cwd) {
    const auto input = parse_json(raw);
    if (!input || input->is_null()) return;  // JSON.parse threw / null.session_id threw
    // `(x ?? "").trim()` throws on a non-string; null/undefined mean "".
    auto string_field = [&](const char* key, bool& bad) -> std::string {
        const Json* v = input->find(key);
        if (!v || v->is_null()) return "";
        if (!v->is_string()) {
            bad = true;
            return "";
        }
        return js_trim_utf8(v->as_string());
    };
    bool bad = false;
    const std::string sid = string_field("session_id", bad);
    if (bad || sid.empty()) return;
    const auto lictor_id = trimmed_env(env, "LICTOR_SESSION_ID");
    if (!lictor_id) return;
    const std::string state_dir = decode_state_dir_argument(args).value_or(resolve_active_repos_dir(env, cwd));
    std::error_code ec;
    fs::create_directories(state_dir, ec);  // best-effort
    write_text_file(node_path::join({state_dir, "claude-session-" + *lictor_id + ".txt"}), sid);
    const std::string transcript = string_field("transcript_path", bad);
    if (bad) return;
    if (!transcript.empty()) {
        write_text_file(node_path::join({state_dir, "claude-transcript-" + *lictor_id + ".txt"}), transcript);
    }
}

std::optional<std::string> resolve_attach_dir(const EnvLookup& env, const std::string& cwd, const std::string& home) {
    std::optional<std::string> candidate;
    for (const char* key : {"LUDIARS_ROOT", "CONCORDIA_WORKSPACE_ROOT", "EXCUBITOR_ARS_ROOT", "ARS_ROOT"}) {
        if ((candidate = trimmed_env(env, key))) break;
    }
    if (!candidate) candidate = workspace_root_from_cwd(cwd);
    if (!candidate || !node_path::is_absolute(*candidate)) return std::nullopt;
    const std::string proc_cwd = current_dir();
    const std::string root = node_path::resolve(proc_cwd, {*candidate});
    if (!is_directory(root)) return std::nullopt;
    if (is_inside_directory(root, node_path::resolve(proc_cwd, {home}), proc_cwd) ||
        is_inside_directory(real_path(root, proc_cwd), real_path(home, proc_cwd), proc_cwd)) {
        return std::nullopt;
    }
    return node_path::join({root, ".lictor", "attached"});
}

std::optional<std::string> handle_deliver_hook(const std::string& event, const std::string& raw, const EnvLookup& env,
                                               const std::string& cwd, const std::string& home) {
    if (event != "PostToolUse" && event != "UserPromptSubmit" && event != "SessionStart" && event != "Stop") {
        return std::nullopt;
    }
    if (trimmed_env(env, "LICTOR_PID")) return std::nullopt;
    const auto input = parse_json(raw);
    if (input && input->is_null()) return std::nullopt;  // TS: null.session_id throws
    std::optional<std::string> sid;
    std::string hook_cwd = cwd;
    if (input && (input->is_object() || input->is_array())) {
        if (const Json* s = input->find("session_id"); s && s->is_string()) {
            const std::string t = js_trim_utf8(s->as_string());
            if (!t.empty()) sid = t;
        }
        if (const Json* c = input->find("cwd"); c && c->is_string() && !c->as_string().empty()) hook_cwd = c->as_string();
    }
    if (!sid) sid = trimmed_env(env, "CLAUDE_CODE_SESSION_ID");
    if (!sid) return std::nullopt;
    const auto dir = resolve_attach_dir(env, hook_cwd, home);
    if (!dir || !is_valid_claude_session_id(*sid)) return std::nullopt;
    const std::string root = node_path::join({*dir, *sid});
    const std::string inbox = node_path::join({root, "inbox"});
    const std::string delivered = node_path::join({root, "delivered"});
    if (!exists(inbox)) return std::nullopt;

    // takeMail: rename is the claim, so a concurrent hook never delivers twice.
    std::vector<Mail> items;
    double dropped = 0;
    for (const std::string& name : mail_files(inbox)) {
        const std::string target = node_path::join({delivered, name});
        std::error_code ec;
        fs::create_directories(delivered, ec);
        if (ec) continue;
        fs::rename(node_path::join({inbox, name}), target, ec);
        if (ec) continue;
        const auto text = read_text_file(target);
        if (!text) continue;
        auto mail = parse_mail(encode_utf8(decode_utf8_lossy(*text)));
        if (!mail) continue;
        dropped += mail->dropped_before.value_or(0);
        items.push_back(std::move(*mail));
    }
    const auto kept = mail_files(delivered);
    for (std::size_t i = 0; i + 50 < kept.size(); ++i) {
        std::error_code ec;
        fs::remove(node_path::join({delivered, kept[i]}), ec);
    }
    if (items.empty()) return std::nullopt;

    std::string text = "[lictor/concordia] Concordia からこのセッション宛ての指示・通知が " +
                       std::to_string(items.size()) + " 件届いています。\n" +
                       "ユーザーから届いた発言と同じ扱いで、 内容に従って対応してください。";
    if (dropped > 0) text += "\n(郵便受けの上限を超えた古い " + js_number_to_string(dropped) + " 件は捨てられました)";
    for (std::size_t i = 0; i < items.size(); ++i) {
        text += "\n\n--- " + std::to_string(i + 1) + " (source=" + items[i].source.value_or("unknown") +
                ", received_at=" + items[i].received_at + ") ---\n" + items[i].text;
    }
    Json out = event == "Stop"
        ? Json::object({{"decision", "block"}, {"reason", text}})
        : Json::object({{"hookSpecificOutput", Json::object({{"hookEventName", event}, {"additionalContext", text}})}});
    return js_stringify(out);
}

int run_session_id_hook(const std::vector<std::string>& args) {
    try {
        // Read stdin for at most 2 s: a SessionStart hook must never hang the launch.
        std::string raw;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        char buf[8192];
        for (;;) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) break;
            pollfd p{STDIN_FILENO, POLLIN, 0};
            if (::poll(&p, 1, static_cast<int>(left)) <= 0) break;
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
            if (n <= 0) break;
            raw.append(buf, static_cast<std::size_t>(n));
        }
        record_session_id_payload(encode_utf8(decode_utf8_lossy(raw)), args, process_env(), current_dir());
    } catch (...) {
        // never block SessionStart
    }
    return 0;
}

int run_deliver_hook(const std::vector<std::string>& args) {
    try {
        std::string raw;
        char buf[8192];
        ssize_t n;
        while ((n = ::read(STDIN_FILENO, buf, sizeof buf)) > 0) raw.append(buf, static_cast<std::size_t>(n));
        const auto out = handle_deliver_hook(args.empty() ? "" : args[0], encode_utf8(decode_utf8_lossy(raw)),
                                             process_env(), current_dir(), home_dir());
        if (out) {
            const std::string line = *out + "\n";
            std::fwrite(line.data(), 1, line.size(), stdout);
            std::fflush(stdout);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lictor attach-deliver: %s\n", e.what());
    }
    return 0;
}

}  // namespace lictor
