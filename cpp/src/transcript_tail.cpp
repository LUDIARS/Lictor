// Domain: transcript-observation
// src/transcript-tail.ts
//
// Polling (500ms) like the TS: each tick runs on its own thread under the js
// lock (rt::set_interval), so two polls interleave only where the TS awaits.
#include "lictor/transcript_tail.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>

#include "lictor/active_repos.hpp"
#include "lictor/agy_transcript.hpp"
#include "lictor/ask_json.hpp"
#include "lictor/ask_marker.hpp"
#include "lictor/ask_question_relay.hpp"
#include "lictor/codex_resume_binding.hpp"
#include "lictor/codex_transcript_successor.hpp"
#include "lictor/grok_transcript_frames.hpp"
#include "lictor/grok_turn_frames.hpp"
#include "lictor/http.hpp"
#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"
#include "lictor/transcript_path_report.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace lictor {

namespace fs = std::filesystem;

namespace {

constexpr int POLL_INTERVAL_MS = 500;
constexpr int POST_TIMEOUT_MS = 2000;
constexpr int MAX_DISCOVERY_DEPTH = 4;  // Codex の YYYY/MM/DD/ をカバーするため再帰段数を確保
constexpr std::size_t CODEX_ASSISTANT_DEDUPE_WINDOW = 8;

double env_number(const char* key, const char* fallback_text) {
    const auto v = platform::getenv_utf8(key);
    const auto n = str::to_number(v ? *v : std::string(fallback_text));
    return n ? *n : NAN;
}

// stale claim (wrapper クラッシュ残骸) の判定閾値。 env override 可。
double stale_claim_ms() {
    static const double value = [] {
        const double v = env_number("LICTOR_STALE_CLAIM_MS", "");
        return std::isfinite(v) && v > 0 ? v : 5.0 * 60 * 1000;
    }();
    return value;
}

double claim_refresh_interval_ms() {
    return std::max<double>(POLL_INTERVAL_MS, std::min<double>(30'000, std::floor(stale_claim_ms() / 3)));
}

// relay スタール検知 watchdog の猶予。
double stall_recovery_ms() {
    static const double value = [] {
        const double v = env_number("LICTOR_TRANSCRIPT_STALL_RECOVERY_MS", "30000");
        return std::isfinite(v) && v >= 0 ? v : 30000;
    }();
    return value;
}

// hook 権威が設定済なのに transcript を束縛できないまま経過したときの猶予 (ms)。
double transcript_resolve_grace_ms() {
    static const double value = [] {
        const double v = env_number("LICTOR_TRANSCRIPT_RESOLVE_GRACE_MS", "20000");
        return std::isfinite(v) && v >= 0 ? v : 20000;
    }();
    return value;
}

void write_stderr(const std::string& s) {
    try {
        platform::write_fd(2, s);
    } catch (...) {
        /* best-effort */
    }
}

bool claim_debug() {
    static const bool value = is_transcript_debug_enabled();
    return value;
}

void claim_dbg(const std::string& msg) {
    if (!claim_debug()) return;
    write_stderr("[verbose-transcript] " + msg + "\n");
}

double now_ms() { return static_cast<double>(rt::now_ms()); }

std::string num(double v) { return js::to_string(Json(v)); }

// ---- JSON access with JS property semantics --------------------------------

const Json* prop(const Json* obj, std::string_view key) {
    if (!obj || !obj->is_object()) return nullptr;
    return obj->find(key);
}
bool is_str(const Json* v) { return v && v->is_string(); }
bool str_eq(const Json* v, std::string_view s) { return is_str(v) && v->as_string() == s; }
// a ?? b for property lookups: missing or null -> nullptr
const Json* nullish(const Json* v) { return v && !v->is_null() ? v : nullptr; }

// Object.keys(): array-index keys ascending first, then insertion order.
std::vector<std::string> object_keys(const Json& v) {
    std::vector<std::string> out;
    if (v.is_array()) {
        for (std::size_t i = 0; i < v.items().size(); ++i) out.push_back(std::to_string(i));
        return out;
    }
    std::vector<std::pair<std::uint64_t, std::string>> indices;
    std::vector<std::string> others;
    for (const auto& [k, _] : v.members()) {
        bool index = !k.empty() && k.size() <= 10 && std::all_of(k.begin(), k.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
                     (k == "0" || k[0] != '0');
        // At most ten digits, so it always fits.
        const std::uint64_t n = index ? parse_int<std::uint64_t>(k).value() : 0;
        index = index && n < 4294967295ULL;
        if (index) indices.emplace_back(n, k);
        else others.push_back(k);
    }
    std::stable_sort(indices.begin(), indices.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [n, k] : indices) out.push_back(k);
    for (auto& k : others) out.push_back(k);
    return out;
}

std::string preview_json(const Json& v) {
    if (v.is_null()) return "";
    if (v.is_string()) return str::slice_units(v.as_string(), 200);
    try {
        return str::slice_units(js::stringify(v), 200);
    } catch (...) {
        return "[unserializable]";
    }
}

const Json& value_or_null(const Json* v) {
    static const Json null_value;
    return v ? *v : null_value;
}

// ---- file system --------------------------------------------------------------

struct FileStat {
    bool is_file = false;
    bool is_dir = false;
    double size = 0;
    double mtime_ms = 0;
    std::string identity;  // `${dev}:${ino}:${birthtimeMs}`
};

std::optional<FileStat> stat_path(const std::string& path) {
#ifdef _WIN32
    const fs::path p = platform::to_fs_path(path);
    HANDLE h = ::CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = ::GetFileInformationByHandle(h, &info);
    ::CloseHandle(h);
    if (!ok) return std::nullopt;
    const auto filetime_ms = [](const FILETIME& ft) {
        const std::uint64_t t = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        return (static_cast<double>(t) - 116444736000000000.0) / 10000.0;
    };
    FileStat st;
    st.is_dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    st.is_file = !st.is_dir;
    st.size = static_cast<double>((static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow);
    st.mtime_ms = filetime_ms(info.ftLastWriteTime);
    const std::uint64_t ino = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    st.identity = std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(ino) + ":" +
                  num(filetime_ms(info.ftCreationTime));
    return st;
#else
    struct stat sb{};
    if (::stat(path.c_str(), &sb) != 0) return std::nullopt;
    FileStat st;
    st.is_file = S_ISREG(sb.st_mode);
    st.is_dir = S_ISDIR(sb.st_mode);
    st.size = static_cast<double>(sb.st_size);
#if defined(__APPLE__)
    st.mtime_ms = static_cast<double>(sb.st_mtimespec.tv_sec) * 1000.0 + static_cast<double>(sb.st_mtimespec.tv_nsec) / 1e6;
    const double birth =
        static_cast<double>(sb.st_birthtimespec.tv_sec) * 1000.0 + static_cast<double>(sb.st_birthtimespec.tv_nsec) / 1e6;
#else
    st.mtime_ms = static_cast<double>(sb.st_mtim.tv_sec) * 1000.0 + static_cast<double>(sb.st_mtim.tv_nsec) / 1e6;
    double birth = 0;
#if defined(__linux__) && defined(STATX_BTIME)
    struct statx sx{};
    if (::statx(AT_FDCWD, path.c_str(), 0, STATX_BTIME, &sx) == 0 && (sx.stx_mask & STATX_BTIME))
        birth = static_cast<double>(sx.stx_btime.tv_sec) * 1000.0 + static_cast<double>(sx.stx_btime.tv_nsec) / 1e6;
#endif
#endif
    st.identity = std::to_string(static_cast<unsigned long long>(sb.st_dev)) + ":" +
                  std::to_string(static_cast<unsigned long long>(sb.st_ino)) + ":" + num(birth);
    return st;
#endif
}

// openSync(path, "wx") + writeSync(owner) + closeSync. false when the file exists / cannot be created.
bool create_exclusive(const std::string& path, const std::string& content) {
#ifdef _WIN32
    const fs::path p = platform::to_fs_path(path);
    HANDLE h = ::CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    if (!content.empty()) {
        DWORD written = 0;
        ::WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);  // best-effort
    }
    ::CloseHandle(h);
    return true;
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) return false;
    if (!content.empty()) {
        const ssize_t n = ::write(fd, content.data(), content.size());  // owner 記録は best-effort
        (void)n;
    }
    ::close(fd);
    return true;
#endif
}

void unlink_quiet(const std::string& path) {
    std::error_code ec;
    fs::remove(platform::to_fs_path(path), ec);
}

// 再帰的に .jsonl を探す helper. depth で打ち止め.
void walk_jsonl(const std::string& root, int depth, const std::function<void(const std::string&, const FileStat&)>& visit) {
    std::vector<std::pair<std::string, fs::file_type>> entries;
    {
        std::error_code ec;
        fs::directory_iterator it(platform::to_fs_path(root), ec);
        if (ec) return;
        for (fs::directory_iterator end; it != end; it.increment(ec)) {
            if (ec) break;
            std::error_code tec;
            const auto type = it->symlink_status(tec).type();
            entries.emplace_back(platform::from_fs_path(it->path().filename()), tec ? fs::file_type::unknown : type);
        }
    }
    for (const auto& [name, type] : entries) {
        const std::string full = node_path::native::join({root, name});
        if (type == fs::file_type::directory) {
            if (depth > 0) walk_jsonl(full, depth - 1, visit);
            continue;
        }
        if (type != fs::file_type::regular || !str::ends_with(name, ".jsonl")) continue;
        const auto st = stat_path(full);
        if (!st) continue;  // file vanished between readdir + stat — ignore
        visit(full, *st);
    }
}

// ---- Codex helpers ------------------------------------------------------------

std::optional<std::string> extract_codex_event_id(const Json& payload) {
    for (const char* key : {"task_id", "call_id", "id"}) {
        const Json* v = prop(&payload, key);
        if (is_str(v)) return v->as_string();
    }
    return std::nullopt;
}

std::string extract_codex_event_text(const Json& payload, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        const Json* v = prop(&payload, key);
        if (is_str(v)) return str::slice_units(v->as_string(), 200);
    }
    return "";
}

std::optional<std::string> normalize_codex_role(const Json* role) {
    if (!is_str(role)) return std::nullopt;
    const std::string r = str::to_lower_ascii(role->as_string());
    if (r == "user") return std::string("user");
    if (r == "assistant") return std::string("assistant");
    return std::nullopt;
}

std::optional<std::string> extract_codex_message_text(const Json* content) {
    if (!content) return std::nullopt;
    if (content->is_string() && !str::trim(content->as_string()).empty()) return content->as_string();
    if (!content->is_array()) return std::nullopt;
    std::vector<std::string> out;
    for (const Json& part : content->items()) {
        if (part.is_string() && !str::trim(part.as_string()).empty()) {
            out.push_back(part.as_string());
            continue;
        }
        if (part.is_object() || part.is_array()) {
            const Json* t = prop(&part, "type");
            const Json* text = prop(&part, "text");
            if (!is_str(text) || str::trim(text->as_string()).empty()) continue;
            if (str_eq(t, "input_text") || str_eq(t, "output_text") || str_eq(t, "text")) out.push_back(text->as_string());
        }
    }
    if (out.empty()) return std::nullopt;
    return str::join(out, "\n");
}

void set_if(Json& obj, const std::string& key, const Json* v) {
    if (v) obj.set(key, *v);
}

Frame make_frame(std::string kind, Json payload) { return Frame{std::move(kind), std::move(payload)}; }

void post_frame(const std::string& base_url, const std::string& session_id, std::int64_t seq, const std::string& kind,
                const Json& payload) {
    try {
        const std::string url = base_url + "/v1/sessions/" + str::encode_uri_component(session_id) + "/transcript-frame";
        Json body = Json::object();
        body.set("seq", static_cast<double>(seq));
        body.set("kind", kind);
        body.set("payload", payload);
        http::Request req;
        req.method = "POST";
        req.body = js::stringify(body);
        req.timeout_ms = POST_TIMEOUT_MS;
        http::request(url, req);
    } catch (...) {
        // best-effort
    }
}

bool truthy_str(const std::optional<std::string>& s) { return s && !s->empty(); }

}  // namespace

// ---- exported pure helpers --------------------------------------------------------

Json frame_to_json(const Frame& frame) {
    Json o = Json::object();
    o.set("kind", frame.kind);
    o.set("payload", frame.payload);
    return o;
}

Json TranscriptReadResult::to_json() const {
    Json o = Json::object();
    o.set("path", path ? Json(*path) : Json());
    o.set("available", available);
    o.set("total_lines", total_lines);
    o.set("returned", returned);
    if (frames) {
        Json arr = Json::array();
        for (const auto& f : *frames) arr.push_back(frame_to_json(f));
        o.set("frames", std::move(arr));
    } else if (lines) {
        Json arr = Json::array();
        for (const auto& l : *lines) arr.push_back(l);
        o.set("lines", std::move(arr));
    }
    return o;
}

bool is_transcript_debug_enabled(const proc::Env& env) {
    const auto it = env.find("LICTOR_DEBUG_TRANSCRIPT");
    return it != env.end() && it->second == "1";
}

bool is_transcript_debug_enabled() {
    const auto v = platform::getenv_utf8("LICTOR_DEBUG_TRANSCRIPT");
    return v && *v == "1";
}

std::optional<std::string> read_transcript_first_line(const std::string& path, std::size_t max_bytes) {
    try {
        std::ifstream f(platform::to_fs_path(path), std::ios::binary);
        if (!f) return std::nullopt;
        std::string buf(max_bytes, '\0');
        f.read(buf.data(), static_cast<std::streamsize>(max_bytes));
        const std::size_t n = static_cast<std::size_t>(f.gcount());
        if (n == 0) return std::nullopt;
        buf.resize(n);
        const std::string text = encode_utf8(decode_utf8_lossy(buf));
        const auto nl = text.find('\n');
        if (nl != std::string::npos) return text.substr(0, nl);
        // cap いっぱいまで読んで改行なし = 行が途切れている (書きかけ or 巨大行)。
        return n == max_bytes ? std::nullopt : std::optional<std::string>(text);
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::string> read_transcript_range(const std::string& path, double start, double end) {
    constexpr double kMaxSafe = 9007199254740991.0;
    if (!std::isfinite(start) || !std::isfinite(end) || std::floor(start) != start || std::floor(end) != end ||
        std::fabs(start) > kMaxSafe || std::fabs(end) > kMaxSafe || start < 0 || end <= start)
        return std::nullopt;
    try {
        std::ifstream f(platform::to_fs_path(path), std::ios::binary);
        if (!f) return std::nullopt;
        const auto len = static_cast<std::size_t>(end - start);
        std::string buf(len, '\0');
        f.seekg(static_cast<std::streamoff>(start));
        if (!f) return std::string();
        f.read(buf.data(), static_cast<std::streamsize>(len));
        buf.resize(static_cast<std::size_t>(f.gcount()));
        return buf;
    } catch (...) {
        return std::nullopt;
    }
}

void refresh_claim(const std::string& claim_path) {
    std::error_code ec;
    fs::last_write_time(platform::to_fs_path(claim_path), fs::file_time_type::clock::now(), ec);  // best-effort
}

CodexBindDecision decide_codex_initial_bind(const std::vector<CodexBindCandidate>& candidates) {
    std::vector<const CodexBindCandidate*> with_id;
    for (const auto& c : candidates)
        if (c.session_id && !c.session_id->empty()) with_id.push_back(&c);
    CodexBindDecision d;
    if (with_id.empty()) return d;  // wait
    if (with_id.size() == 1) {
        d.action = CodexBindDecision::Action::Bind;
        d.path = with_id[0]->path;
        d.session_id = *with_id[0]->session_id;
        return d;
    }
    std::vector<const CodexBindCandidate*> by_mtime;
    for (const auto* c : with_id)
        if (c->mtime_ms && std::isfinite(*c->mtime_ms)) by_mtime.push_back(c);
    std::stable_sort(by_mtime.begin(), by_mtime.end(),
                     [](const auto* a, const auto* b) { return *b->mtime_ms < *a->mtime_ms; });
    if (by_mtime.size() == with_id.size() && *by_mtime[0]->mtime_ms > *by_mtime[1]->mtime_ms) {
        d.action = CodexBindDecision::Action::Bind;
        d.path = by_mtime[0]->path;
        d.session_id = *by_mtime[0]->session_id;
        return d;
    }
    d.action = CodexBindDecision::Action::Ambiguous;
    for (const auto* c : with_id) d.paths.push_back(c->path);
    return d;
}

TranscriptReadResult read_recent_from_file(const std::optional<std::string>& jsonl_path, double limit, bool raw) {
    TranscriptReadResult r;
    if (!jsonl_path) return r;
    r.path = jsonl_path;
    const auto content = fsx::read_text(*jsonl_path);
    if (!content) return r;  // claim 済だが読めない (削除/権限)
    std::vector<std::string> all_lines;
    for (auto& l : str::split(*content, "\n"))
        if (!str::trim(l).empty()) all_lines.push_back(std::move(l));
    const double want = std::isfinite(limit) ? std::max(0.0, std::floor(limit)) : 0;
    const std::size_t take = static_cast<std::size_t>(std::min(want, static_cast<double>(all_lines.size())));
    const std::vector<std::string> slice(all_lines.end() - static_cast<std::ptrdiff_t>(take), all_lines.end());
    r.available = true;
    r.total_lines = static_cast<double>(all_lines.size());
    if (raw) {
        std::vector<Json> lines;
        for (const auto& l : slice)
            if (auto j = js::parse(l)) lines.push_back(std::move(*j));  // skip malformed
        r.returned = static_cast<double>(lines.size());
        r.lines = std::move(lines);
        return r;
    }
    std::optional<GrokFrameDecoder> grok;
    if (node_path::native::basename(*jsonl_path) == "updates.jsonl") grok.emplace(preview_json);
    std::vector<Frame> frames;
    for (const auto& l : slice) {
        auto fr = grok ? grok->consume(l) : line_to_frames(l);
        for (auto& f : fr) frames.push_back(std::move(f));
    }
    if (grok)
        for (auto& f : grok->flush()) frames.push_back(std::move(f));
    r.returned = static_cast<double>(frames.size());
    r.frames = std::move(frames);
    return r;
}

std::optional<std::string> try_claim_jsonl(const std::string& jsonl_path, std::optional<double> stale_ms_opt,
                                           const std::string& owner_id) {
    const double stale_ms = stale_ms_opt ? *stale_ms_opt : stale_claim_ms();
    const std::string cp = jsonl_path + ".lictor-claim";
    if (const auto cst = stat_path(cp)) {
        if (now_ms() - cst->mtime_ms > stale_ms) {
            // stale claim を剥がす前に旧所有者を控えてログる (誤投稿が再発した際の追跡用)。
            std::string stale_owner;
            if (auto t = fsx::read_text(cp)) stale_owner = str::trim(*t);
            unlink_quiet(cp);  // race; 別 wrapper が同時に剥がした
            claim_dbg("stale claim removed path=" + jsonl_path + " staleOwner=" + (stale_owner.empty() ? "?" : stale_owner) +
                      " ageMs=" + num(std::floor(now_ms() - cst->mtime_ms + 0.5)) +
                      " by=" + (owner_id.empty() ? "?" : owner_id));
        } else {
            return std::nullopt;  // active claim, owned by someone else
        }
    }
    if (!create_exclusive(cp, owner_id)) return std::nullopt;
    claim_dbg("claim acquired path=" + jsonl_path + " owner=" + (owner_id.empty() ? "?" : owner_id));
    return cp;
}

std::optional<std::string> claude_assistant_phase(const Json* stop_reason) {
    if (!is_str(stop_reason)) return std::nullopt;
    return std::string(stop_reason->as_string() == "end_turn" ? "final_answer" : "commentary");
}

std::vector<Frame> line_to_frames(const std::string& line) {
    const auto parsed = js::parse(line);
    if (!parsed) return {};
    const Json& msg = *parsed;
    if (!msg.is_object() && !msg.is_array()) return {};

    const Json* method = prop(&msg, "method");
    if (str_eq(method, "session/update") || str_eq(method, "_x.ai/session/update")) {
        return grok_update_to_frames(value_or_null(prop(&msg, "params")), preview_json);
    }

    // ─── Lictor ローカル LLM エージェント形式 ──────────────────────────────
    const Json* role = prop(&msg, "role");
    const Json* content_str = prop(&msg, "content");
    if (!prop(&msg, "type") && is_str(role) && is_str(content_str)) {
        if (role->as_string() == "assistant" || role->as_string() == "user") {
            Json payload = Json::object();
            payload.set("role", role->as_string());
            payload.set("text", str::slice_units(content_str->as_string(), 4000));
            return {make_frame("text", std::move(payload))};
        }
        Json payload = Json::object();
        payload.set("text", str::slice_units(content_str->as_string(), 4000));
        return {make_frame("system", std::move(payload))};
    }

    const Json* type_v = prop(&msg, "type");
    const std::string type = is_str(type_v) ? type_v->as_string() : "unknown";

    // Claude per-message uuid — used by PR-F as a fork anchor.
    const Json* uuid_v = prop(&msg, "uuid");
    const Json claude_uuid = is_str(uuid_v) ? Json(uuid_v->as_string()) : Json();

    // ─── Claude Code 形式 ────────────────────────────────────────────────
    if (type == "user" || type == "assistant") {
        const Json* message = prop(&msg, "message");
        const Json* content = prop(message, "content");
        const std::optional<std::string> phase =
            type == "assistant" ? claude_assistant_phase(prop(message, "stop_reason")) : std::nullopt;
        if (content && content->is_array()) {
            std::vector<Frame> frames;
            for (const Json& part : content->items()) {
                const Json* ptype = prop(&part, "type");
                if (str_eq(ptype, "text") && is_str(prop(&part, "text"))) {
                    Json payload = Json::object();
                    payload.set("role", type);
                    payload.set("text", prop(&part, "text")->as_string());
                    payload.set("claude_uuid", claude_uuid);
                    if (phase) payload.set("phase", *phase);
                    frames.push_back(make_frame("text", std::move(payload)));
                }
                if (str_eq(ptype, "tool_use")) {
                    const Json* name = prop(&part, "name");
                    const Json* input = prop(&part, "input");
                    std::optional<Json> task;
                    if (str_eq(name, "Task") && input && (input->is_object() || input->is_array())) {
                        const Json* st = prop(input, "subagent_type");
                        const Json* desc = prop(input, "description");
                        const Json* prompt = prop(input, "prompt");
                        Json t = Json::object();
                        t.set("subagent_type", is_str(st) ? st->as_string() : "");
                        t.set("description", is_str(desc) ? desc->as_string() : "");
                        t.set("prompt_head", is_str(prompt) ? str::slice_units(prompt->as_string(), 200) : "");
                        task = std::move(t);
                    }
                    Json payload = Json::object();
                    payload.set("role", type);
                    set_if(payload, "name", name);
                    set_if(payload, "tool_use_id", prop(&part, "id"));
                    payload.set("input_preview", preview_json(value_or_null(input)));
                    if (task) payload.set("task", std::move(*task));
                    frames.push_back(make_frame("tool-use", std::move(payload)));
                }
                if (str_eq(ptype, "tool_result")) {
                    const Json* pc = prop(&part, "content");
                    if (pc && pc->is_array()) {
                        for (const Json& c : pc->items()) {
                            const Json* source = prop(&c, "source");
                            const Json* data = prop(source, "data");
                            if (str_eq(prop(&c, "type"), "image") && str_eq(prop(source, "type"), "base64") &&
                                is_str(data) && !data->as_string().empty()) {
                                const Json* media = nullish(prop(source, "media_type"));
                                Json payload = Json::object();
                                payload.set("media_type", media ? *media : Json("image/png"));
                                payload.set("data", data->as_string());
                                frames.push_back(make_frame("image", std::move(payload)));
                            }
                        }
                    }
                    const Json* is_error = prop(&part, "is_error");
                    Json payload = Json::object();
                    set_if(payload, "tool_use_id", prop(&part, "tool_use_id"));
                    payload.set("is_error", is_error && is_error->is_bool() && is_error->as_bool());
                    payload.set("preview", preview_json(value_or_null(pc)));
                    frames.push_back(make_frame("tool-result", std::move(payload)));
                }
                const Json* thinking = prop(&part, "thinking");
                if (str_eq(ptype, "thinking") && is_str(thinking)) {
                    Json payload = Json::object();
                    payload.set("role", type);
                    payload.set("preview", str::slice_units(thinking->as_string(), 400));
                    frames.push_back(make_frame("thinking", std::move(payload)));
                }
            }
            return frames;
        } else if (content && content->is_string()) {
            Json payload = Json::object();
            payload.set("role", type);
            payload.set("text", content->as_string());
            return {make_frame("text", std::move(payload))};
        }
        return {};
    }

    if (type == "summary") {
        const Json* s = nullish(prop(&msg, "summary"));
        Json payload = Json::object();
        payload.set("text", str::slice_units(s ? js::to_string(*s) : "", 400));
        return {make_frame("summary", std::move(payload))};
    }

    if (type == "system") {
        const Json* s = nullish(prop(&msg, "text"));
        if (!s) s = nullish(prop(&msg, "content"));
        Json payload = Json::object();
        payload.set("text", str::slice_units(s ? js::to_string(*s) : "", 400));
        return {make_frame("system", std::move(payload))};
    }

    // ─── Codex CLI 形式 ─────────────────────────────────────────────────
    const Json* p = prop(&msg, "payload");
    const bool payload_obj = p && (p->is_object() || p->is_array());
    if (type == "event_msg" && payload_obj) {
        const Json* pt = prop(p, "type");
        const std::string ptype = is_str(pt) ? pt->as_string() : "";
        const Json* message = prop(p, "message");
        if (ptype == "user_message" && is_str(message)) {
            Json payload = Json::object();
            payload.set("role", "user");
            payload.set("text", str::slice_units(message->as_string(), 4000));
            return {make_frame("text", std::move(payload))};
        }
        if (ptype == "agent_message" && is_str(message)) {
            const Json* phase = prop(p, "phase");
            Json payload = Json::object();
            payload.set("role", "assistant");
            payload.set("text", str::slice_units(message->as_string(), 4000));
            if (is_str(phase) && !phase->as_string().empty()) payload.set("phase", phase->as_string());
            return {make_frame("text", std::move(payload))};
        }
        if (ptype == "task_started" || ptype == "task_complete") {
            Json payload = Json::object();
            payload.set("status", ptype == "task_started" ? "started" : "complete");
            if (auto id = extract_codex_event_id(*p)) payload.set("task_id", *id);
            payload.set("description", extract_codex_event_text(*p, {"description", "message"}));
            return {make_frame("task", std::move(payload))};
        }
        if (ptype == "exec_command_begin") {
            Json payload = Json::object();
            payload.set("name", "exec_command");
            if (auto id = extract_codex_event_id(*p)) payload.set("tool_use_id", *id);
            payload.set("input_preview", extract_codex_event_text(*p, {"command", "command_line", "message"}));
            return {make_frame("tool-use", std::move(payload))};
        }
        if (ptype == "exec_command_end") {
            const Json* is_error = prop(p, "is_error");
            const Json* exit_code = prop(p, "exit_code");
            const bool err = (is_error && is_error->is_bool() && is_error->as_bool()) ||
                             (exit_code && !(exit_code->is_number() && exit_code->as_number() == 0));
            Json payload = Json::object();
            if (auto id = extract_codex_event_id(*p)) payload.set("tool_use_id", *id);
            payload.set("is_error", err);
            payload.set("preview", extract_codex_event_text(*p, {"output", "message", "command"}));
            return {make_frame("tool-result", std::move(payload))};
        }
    }

    if (type == "response_item" && payload_obj) {
        const Json* pt = prop(p, "type");
        const std::string ptype = is_str(pt) ? pt->as_string() : "";
        if (ptype == "message") {
            if (const auto r = normalize_codex_role(prop(p, "role"))) {
                if (const auto text = extract_codex_message_text(prop(p, "content"))) {
                    const Json* phase = prop(p, "phase");
                    Json payload = Json::object();
                    payload.set("role", *r);
                    payload.set("text", str::slice_units(*text, 4000));
                    if (is_str(phase) && !phase->as_string().empty()) payload.set("phase", phase->as_string());
                    return {make_frame("text", std::move(payload))};
                }
            }
        }
        if (ptype == "reasoning") {
            std::vector<std::string> parts;
            const Json* summary = prop(p, "summary");
            if (summary && summary->is_array()) {
                for (const Json& s : summary->items()) {
                    if (s.is_string()) parts.push_back(s.as_string());
                    else if (is_str(prop(&s, "text"))) parts.push_back(prop(&s, "text")->as_string());
                }
            }
            const std::string preview = str::slice_units(str::join(parts, " "), 400);
            Json payload = Json::object();
            payload.set("role", "assistant");
            payload.set("preview", preview.empty() ? std::string("(encrypted)") : preview);
            return {make_frame("thinking", std::move(payload))};
        }
    }

    Json keys = Json::array();
    auto all_keys = object_keys(msg);
    if (all_keys.size() > 8) all_keys.resize(8);
    for (auto& k : all_keys) keys.push_back(k);
    Json payload = Json::object();
    payload.set("type", type);
    payload.set("keys", std::move(keys));
    return {make_frame("raw", std::move(payload))};
}

std::optional<Frame> line_to_frame(const std::string& line) {
    auto frames = line_to_frames(line);
    if (frames.empty()) return std::nullopt;
    return std::move(frames[0]);
}

std::optional<std::string> extract_codex_assistant_dedupe_key(const std::string& line) {
    const auto parsed = js::parse(line);
    if (!parsed) return std::nullopt;
    const Json& msg = *parsed;
    if (!msg.is_object()) return std::nullopt;
    const Json* ts = prop(&msg, "timestamp");
    if (!is_str(ts) || ts->as_string().empty()) return std::nullopt;
    const std::string& timestamp = ts->as_string();
    const Json* tv = prop(&msg, "type");
    const std::string type = is_str(tv) ? tv->as_string() : "";
    const Json* p = prop(&msg, "payload");
    if (!p || !(p->is_object() || p->is_array())) return std::nullopt;
    const Json* phase_v = prop(p, "phase");
    const std::string phase = is_str(phase_v) ? phase_v->as_string() : "";
    const Json* message = prop(p, "message");
    if (type == "event_msg" && str_eq(prop(p, "type"), "agent_message") && is_str(message)) {
        return timestamp + "|" + phase + "|" + message->as_string();
    }
    if (type == "response_item" && str_eq(prop(p, "type"), "message") &&
        normalize_codex_role(prop(p, "role")) == std::optional<std::string>("assistant")) {
        const auto text = extract_codex_message_text(prop(p, "content"));
        if (!text) return std::nullopt;
        return timestamp + "|" + phase + "|" + *text;
    }
    return std::nullopt;
}

// ---- startTranscriptTail ---------------------------------------------------------

namespace {

class Tail : public std::enable_shared_from_this<Tail> {
public:
    explicit Tail(TranscriptTailOptions o) : opts(std::move(o)) {}

    TranscriptTailOptions opts;
    std::optional<std::string> dir;
    std::optional<std::string> jsonl_path;
    std::optional<std::string> pinned_path;
    std::optional<std::string> claim_path;
    double last_claim_refresh_at = 0;
    double offset = 0;
    std::optional<std::string> file_identity;
    std::int64_t seq = 0;
    std::string pending;
    std::optional<GrokFrameDecoder> grok_decoder;
    bool stopped = false;
    std::vector<std::string> recent_assistant_dedupe_keys;  // insertion order = oldest first
    bool relay_unresolved_warned = false;
    std::unique_ptr<TranscriptPathReport> path_report;
    double started_at = 0;
    double last_progress_at = 0;
    std::optional<std::string> bound_session_id;
    bool has_bound_once = false;
    bool codex_fail_loud_warned = false;
    std::map<std::string, double> question_id_by_tool_use;
    bool ask_user_question_enabled = false;
    std::optional<std::string> expected_originator;
    rt::TimerId timer = 0;

    bool session_active() const { return opts.is_session_active ? opts.is_session_active() : true; }
    bool resumed() const { return truthy_str(opts.resumed_codex_thread_id); }

    // await sendFrame(kind, payload)
    void send_frame(const std::string& kind, const Json& payload) {
        try {
            if (opts.transcript_sink) {
                opts.transcript_sink->post(kind, payload).get();
                return;
            }
            post_frame(opts.concordia_base_url, opts.session_id, seq++, kind, payload);
        } catch (...) {
            if (opts.on_relay_error) opts.on_relay_error(std::current_exception());
            throw;
        }
    }

    // void sendFrame(kind, payload).catch(() => undefined) without a sink: seq is
    // assigned now, the request runs in the background.
    void send_frame_detached(const std::string& kind, const Json& payload) {
        const std::int64_t s = seq++;
        const std::string base = opts.concordia_base_url;
        const std::string sid = opts.session_id;
        rt::spawn([base, sid, s, kind, payload] { post_frame(base, sid, s, kind, payload); });
    }

    struct CandidateMeta {
        bool accepted = false;
        std::optional<std::string> first;
    };

    CandidateMeta read_candidate_meta(const std::string& path, const std::optional<FileStat>& st) {
        const auto& accepts = opts.provider.transcript_meta_accepts;
        const auto first = read_transcript_first_line(path);
        if (!accepts) return {true, first};
        if (!first) return {!expected_originator, first};
        const bool explicit_resume = opts.provider.name == "codex" && resumed();
        if (explicit_resume) {
            const std::optional<std::string> sid = opts.provider.transcript_meta_session_id
                                                       ? opts.provider.transcript_meta_session_id(*first)
                                                       : std::nullopt;
            if (sid != opts.resumed_codex_thread_id) return {false, first};
        }
        TranscriptMetaCtx ctx;
        ctx.cwd = opts.cwd;
        if (!explicit_resume) ctx.started_at_ms = started_at;
        if (st) ctx.mtime_ms = st->mtime_ms;
        ctx.expected_originator = explicit_resume ? std::nullopt : expected_originator;
        if (accepts(*first, ctx)) return {true, first};
        claim_dbg("candidate rejected by meta filter path=" + path + " owner=" + opts.session_id);
        return {false, first};
    }

    void warn_discovery_held(const std::string& detail) {
        if (codex_fail_loud_warned) return;
        if (opts.is_session_active && !opts.is_session_active()) return;
        codex_fail_loud_warned = true;
        write_stderr("lictor: " + opts.provider.name + " transcript relay held — " + detail + "\n");
    }

    std::optional<std::string> safe_transcript_path(const std::string& path) {
        if (!dir) return std::nullopt;
        try {
            const auto real_dir = fsx::real_path(*dir);
            const auto real = fsx::real_path(path);
            if (!real_dir || !real) return std::nullopt;
            const std::string rel = node_path::native::relative(platform::current_dir(), *real_dir, *real);
            const auto st = stat_path(*real);
            if (!st) return std::nullopt;
            if (!st->is_file) return std::nullopt;
            if (!str::ends_with(*real, ".jsonl")) return std::nullopt;
            if (rel.empty() || rel == ".." || str::starts_with(rel, std::string("..") + node_path::native::sep) ||
                node_path::native::is_absolute(rel))
                return std::nullopt;
            return real;
        } catch (...) {
            return std::nullopt;
        }
    }

    void report_bound_path(const std::string& path) {
        const auto safe = safe_transcript_path(path);
        if (safe && path_report) path_report->offer(*safe);
    }

    void bind_path(const std::string& path) {
        report_bound_path(path);
        jsonl_path = path;
        offset = 0;
        file_identity.reset();
        pending.clear();
        if (grok_decoder) grok_decoder->reset();
        last_progress_at = now_ms();
    }

    std::optional<std::string> session_id_from_transcript_path(const std::string& path) const {
        if (opts.provider.name == "grok") return grok_session_id_from_transcript_path(path);
        const auto slash = path.rfind('/');
        const auto back = path.rfind('\\');
        std::size_t cut = 0;
        if (slash != std::string::npos) cut = slash + 1;
        if (back != std::string::npos && back + 1 > cut) cut = back + 1;
        std::string base = path.substr(cut);
        if (str::ends_with(base, ".jsonl")) base = base.substr(0, base.size() - 6);
        if (!opts.provider.extract_session_id) return std::nullopt;
        return opts.provider.extract_session_id(base);
    }

    std::optional<std::string> discover_codex() {
        struct C {
            std::string path;
            std::optional<std::string> first_line;
            std::optional<std::string> session_id;
            std::optional<std::string> file_session_id;
            double mtime = 0;
        };
        std::vector<C> candidates;
        walk_jsonl(*dir, MAX_DISCOVERY_DEPTH, [&](const std::string& p, const FileStat& st) {
            if (!resumed() && st.mtime_ms < started_at - 5'000) return;
            const auto file_sid = session_id_from_transcript_path(p);
            if (opts.provider.name == "grok" && !truthy_str(file_sid)) return;
            const auto meta = read_candidate_meta(p, st);
            if (!meta.accepted) return;
            std::optional<std::string> meta_sid;
            if (meta.first && opts.provider.transcript_meta_session_id)
                meta_sid = opts.provider.transcript_meta_session_id(*meta.first);
            const auto sid = meta_sid ? meta_sid : file_sid;
            candidates.push_back({p, meta.first, sid, file_sid, st.mtime_ms});
        });

        if (truthy_str(bound_session_id)) {
            if (jsonl_path && opts.provider.name == "codex" && !truthy_str(opts.expected_codex_thread_id)) {
                const C* current = nullptr;
                for (const auto& c : candidates)
                    if (c.path == *jsonl_path) {
                        current = &c;
                        break;
                    }
                std::vector<CodexTranscriptCandidate> list;
                for (const auto& c : candidates) list.push_back({c.path, c.first_line});
                const auto successor = find_codex_transcript_successor(
                    {*jsonl_path, current ? current->first_line : read_transcript_first_line(*jsonl_path)}, list,
                    opts.session_id, expected_originator);
                if (successor) {
                    const auto safe = safe_transcript_path(successor->path);
                    if (!safe) return jsonl_path;
                    const auto next_claim = try_claim_jsonl(*safe, stale_claim_ms(), opts.session_id);
                    if (!next_claim) return jsonl_path;
                    // Keep the working binding until the replacement has been validated and claimed.
                    if (claim_path) unlink_quiet(*claim_path);
                    claim_path = next_claim;
                    bound_session_id = successor->session_id;
                    has_bound_once = true;
                    codex_fail_loud_warned = false;
                    recent_assistant_dedupe_keys.clear();
                    claim_dbg("codex conversation replaced within wrapper owner=" + opts.session_id);
                    return safe;
                }
            }
            std::vector<const C*> matches;
            for (const auto& c : candidates)
                if (c.session_id == bound_session_id || c.file_session_id == bound_session_id) matches.push_back(&c);
            std::stable_sort(matches.begin(), matches.end(), [](const C* a, const C* b) { return b->mtime < a->mtime; });
            if (matches.empty()) {
                if (has_bound_once) {
                    warn_discovery_held("bound session_id=" + *bound_session_id +
                                        " transcript not found; no mtime fallback");
                }
                return std::nullopt;
            }
            const std::string best = matches[0]->path;
            if (best == jsonl_path) return best;  // 既に束縛中 (claim 保持済)
            const auto cp = try_claim_jsonl(best, stale_claim_ms(), opts.session_id);
            if (!cp) return std::nullopt;
            if (claim_path) unlink_quiet(*claim_path);
            claim_path = cp;
            has_bound_once = true;
            codex_fail_loud_warned = false;
            return best;
        }

        std::vector<CodexBindCandidate> bind_candidates;
        for (const auto& c : candidates) bind_candidates.push_back({c.path, c.session_id, c.mtime});
        const auto decision = decide_codex_initial_bind(bind_candidates);
        if (decision.action == CodexBindDecision::Action::Wait) return std::nullopt;
        if (decision.action == CodexBindDecision::Action::Ambiguous) {
            warn_discovery_held(num(static_cast<double>(decision.paths.size())) +
                                " concurrent transcripts in this cwd; refusing to bind " +
                                "(crosstalk guard, no guess). paths=" + str::join(decision.paths, ", "));
            return std::nullopt;
        }
        const auto cp = try_claim_jsonl(decision.path, stale_claim_ms(), opts.session_id);
        if (!cp) return std::nullopt;
        claim_path = cp;
        bound_session_id = decision.session_id;
        has_bound_once = true;
        codex_fail_loud_warned = false;
        claim_dbg("codex bound session_id=" + *bound_session_id + " path=" + decision.path + " owner=" + opts.session_id);
        return decision.path;
    }

    std::optional<std::string> discover() {
        if (pinned_path) {
            if (fsx::exists(*pinned_path)) {
                const auto cp = try_claim_jsonl(*pinned_path, stale_claim_ms(), opts.session_id);
                if (cp) {
                    claim_path = cp;
                    claim_dbg("pinned transcript claimed path=" + *pinned_path + " owner=" + opts.session_id);
                    return pinned_path;
                }
                return std::nullopt;
            }
            return std::nullopt;
        }
        if (truthy_str(opts.lictor_transcript_state_path)) return std::nullopt;
        if (!fsx::exists(*dir)) return std::nullopt;
        return discover_codex();
    }

    void maybe_rebind() {
        if (!truthy_str(opts.lictor_transcript_state_path)) return;
        const auto want = read_claude_transcript_path(*opts.lictor_transcript_state_path);
        if (!truthy_str(want)) return;
        report_bound_path(*want);
        if (want == pinned_path) return;
        if (!fsx::exists(*want)) {
            claim_dbg("rebind deferred: reported transcript_path not yet present want=" + *want);
            return;
        }
        claim_dbg("rebind: authoritative transcript_path " + pinned_path.value_or("?") + " -> " + *want);
        if (claim_path) {
            unlink_quiet(*claim_path);
            claim_path.reset();
        }
        pinned_path = want;
        jsonl_path.reset();
        offset = 0;
        pending.clear();
    }

    void warn_if_relay_unresolved() {
        if (relay_unresolved_warned) return;
        if (!truthy_str(opts.lictor_transcript_state_path)) return;
        if (now_ms() - started_at < transcript_resolve_grace_ms()) return;
        if (opts.is_session_active && !opts.is_session_active()) return;
        relay_unresolved_warned = true;
        const auto reported = read_claude_transcript_path(*opts.lictor_transcript_state_path);
        const bool missing = truthy_str(reported) ? !fsx::exists(*reported) : false;
        const double secs = std::floor((now_ms() - started_at) / 1000 + 0.5);
        write_stderr("lictor: transcript unresolved " + num(secs) + "s after first turn; " +
                     "relay inactive. hook transcript_path=" + (truthy_str(reported) ? *reported : "(none)") +
                     (missing ? " [missing]" : "") + "\n");
    }

    RediscoverResult recover_relay(bool /*force*/) {
        if (truthy_str(opts.lictor_transcript_state_path)) return recover_by_authority();
        if (opts.provider.transcript_meta_session_id || opts.provider.uses_filename_session_lock ||
            (opts.provider.name == "grok" && !pinned_path)) {
            return recover_codex_locked();
        }
        return recover_by_pin();
    }

    RediscoverResult recover_by_authority() {
        if (!truthy_str(opts.lictor_transcript_state_path)) return {false, jsonl_path};
        const auto want = read_claude_transcript_path(*opts.lictor_transcript_state_path);
        if (!truthy_str(want) || !fsx::exists(*want)) return {false, jsonl_path};
        if (want == jsonl_path) {
            last_progress_at = now_ms();
            return {false, jsonl_path};
        }
        const auto cp = try_claim_jsonl(*want, stale_claim_ms(), opts.session_id);
        if (!cp) return {false, jsonl_path};
        if (claim_path) unlink_quiet(*claim_path);
        claim_path = cp;
        pinned_path = want;
        jsonl_path = want;
        offset = 0;
        pending.clear();
        last_progress_at = now_ms();
        claim_dbg("stall-recovery (authority) rebind to " + *want + " owner=" + opts.session_id);
        return {true, want};
    }

    RediscoverResult recover_codex_locked() {
        if (!dir || !fsx::exists(*dir)) return {false, jsonl_path};
        const auto found = discover_codex();
        if (found && found != jsonl_path) {
            bind_path(*found);
            claim_dbg("codex stall-recovery rebind to " + *found + " owner=" + opts.session_id);
            return {true, found};
        }
        last_progress_at = now_ms();
        return {false, jsonl_path};
    }

    RediscoverResult recover_by_pin() {
        if (!pinned_path || !fsx::exists(*pinned_path)) return {false, jsonl_path};
        if (pinned_path == jsonl_path) {
            last_progress_at = now_ms();
            return {false, jsonl_path};
        }
        const auto cp = try_claim_jsonl(*pinned_path, stale_claim_ms(), opts.session_id);
        if (!cp) return {false, jsonl_path};
        if (claim_path) unlink_quiet(*claim_path);
        claim_path = cp;
        const std::string pin = *pinned_path;
        bind_path(pin);
        claim_dbg("stall-recovery (pin) rebind to " + pin + " owner=" + opts.session_id);
        return {true, pin};
    }

    void maybe_recover() {
        if (!session_active()) return;
        if (now_ms() - last_progress_at < stall_recovery_ms()) return;
        recover_relay(false);
    }

    void poll_once() {
        if (stopped) return;
        maybe_rebind();
        if (path_report) path_report->flush();
        if (!jsonl_path) {
            jsonl_path = discover();
            if (!jsonl_path) {
                warn_if_relay_unresolved();
                maybe_recover();
                return;
            }
            report_bound_path(*jsonl_path);
            offset = 0;
            last_progress_at = now_ms();
        }
        const double now = now_ms();
        if (claim_path && now - last_claim_refresh_at >= claim_refresh_interval_ms()) {
            refresh_claim(*claim_path);
            last_claim_refresh_at = now;
        }
        const std::string path = *jsonl_path;
        const auto st = stat_path(path);
        if (!st) return;  // file went away
        const bool replaced = file_identity && *file_identity != st->identity;
        file_identity = st->identity;
        const double size = st->size;
        if (replaced || size < offset) {
            // Truncation and replacement invalidate both a partial line and any buffered reply.
            offset = 0;
            pending.clear();
            if (grok_decoder) grok_decoder->reset();
        }
        if (size == offset) {
            maybe_recover();
            return;
        }
        const auto chunk = read_transcript_range(path, offset, size);
        if (!chunk || chunk->empty()) return;
        offset += static_cast<double>(chunk->size());
        last_progress_at = now_ms();
        pending += encode_utf8(decode_utf8_lossy(*chunk));
        auto lines = str::split(pending, "\n");
        pending = lines.empty() ? std::string() : lines.back();
        if (!lines.empty()) lines.pop_back();
        for (const auto& line : lines) {
            if (str::trim(line).empty()) continue;
            if (resumed() && !is_resume_relay_record(line, opts.resume_relay_since_ms.value_or(started_at))) continue;
            if (ask_user_question_enabled) relay_questions(line);
            relay_frames(line);
        }
    }

    void relay_questions(const std::string& line) {
        const bool ask_is_picker = opts.ask_user_question_disabled != true;
        std::vector<std::pair<PendingQuestion, bool>> detected;
        for (auto& pq : detect_ask_user_question(line)) detected.emplace_back(std::move(pq), ask_is_picker);
        for (auto& pq : detect_exit_plan_mode(line)) detected.emplace_back(std::move(pq), true);
        auto self = shared_from_this();
        for (const auto& [pq, as_picker] : detected) {
            rt::spawn([self, pq = pq, as_picker = as_picker] {
                const auto qid = post_pending_question(self->opts.concordia_base_url, self->opts.session_id, pq);
                if (qid && !pq.id.empty()) self->question_id_by_tool_use[pq.id] = *qid;
                if (qid && as_picker && self->opts.on_picker_question_registered)
                    self->opts.on_picker_question_registered(*qid);
            });
            if (as_picker && opts.on_question_open) opts.on_question_open(pq.id);
        }
        for (const auto& id : detect_answered_question_ids(line)) {
            if (opts.on_question_resolved) opts.on_question_resolved(id);
            const auto it = question_id_by_tool_use.find(id);
            if (it != question_id_by_tool_use.end()) {
                const double qid = it->second;
                question_id_by_tool_use.erase(it);
                const std::string base = opts.concordia_base_url;
                const std::string sid = opts.session_id;
                rt::spawn([base, sid, qid] { post_resolve_question(base, sid, qid); });
            }
        }
    }

    void send_frame_quiet(const std::string& kind, const Json& payload) {
        try {
            send_frame(kind, payload);
        } catch (...) {
        }
    }

    void relay_frames(const std::string& line) {
        auto frames = grok_decoder ? grok_decoder->consume(line) : line_to_frames(line);
        for (const auto& frame : frames) {
            const Json* role = prop(&frame.payload, "role");
            if (frame.kind == "text" && str_eq(role, "assistant")) {
                const auto key = extract_codex_assistant_dedupe_key(line);
                if (key) {
                    auto& keys = recent_assistant_dedupe_keys;
                    if (std::find(keys.begin(), keys.end(), *key) != keys.end()) continue;  // 同一ターンの二重経路 — 破棄
                    keys.push_back(*key);
                    if (keys.size() > CODEX_ASSISTANT_DEDUPE_WINDOW) keys.erase(keys.begin());
                }
            }
            if (frame.kind == "text" && str_eq(role, "user")) {
                if (opts.on_user_message) opts.on_user_message();
            }
            // @implements SPEC-ASK-MARKER-RELAY-CONTRACT
            if (opts.ask_marker_enabled && frame.kind == "text") {
                const Json* text = prop(&frame.payload, "text");
                if (str_eq(role, "assistant") && is_str(text)) {
                    const auto marker = parse_ask_marker_text(text->as_string());
                    if (marker) {
                        const std::string stripped = strip_ask_block(text->as_string());
                        if (!stripped.empty()) {
                            Json payload = frame.payload;
                            payload.set("text", stripped);
                            send_frame_quiet("text", payload);
                        }
                        const auto qid = post_pending_question(opts.concordia_base_url, opts.session_id,
                                                               PendingQuestion{"", marker->question, marker->options,
                                                                               marker->multi_select});
                        if (qid) {
                            if (opts.on_ask_marker_posted) opts.on_ask_marker_posted(*qid, *marker);
                        } else {
                            Json payload = frame.payload;
                            payload.set("text", render_ask_marker_fallback(*marker));
                            send_frame_quiet("text", payload);
                        }
                        continue;
                    }
                } else if (str_eq(role, "user") && is_str(text)) {
                    if (opts.on_user_reply) opts.on_user_reply(text->as_string());
                }
            }
            if (opts.transcript_sink) {
                send_frame_quiet(frame.kind, frame.payload);
            } else {
                send_frame_detached(frame.kind, frame.payload);
            }
        }
    }

    std::optional<std::string> get_session_uuid() const {
        if (truthy_str(bound_session_id)) return bound_session_id;
        if (!jsonl_path) return std::nullopt;
        return session_id_from_transcript_path(*jsonl_path);
    }

    void stop() {
        stopped = true;
        if (path_report) path_report->stop();
        rt::clear_timer(timer);
        if (claim_path) {
            unlink_quiet(*claim_path);
            claim_path.reset();
        }
    }
};

}  // namespace

TranscriptTailHandle start_transcript_tail(TranscriptTailOptions options) {
    rt::JsScope js;
    auto t = std::make_shared<Tail>(std::move(options));
    t->dir = t->opts.provider.transcript_dir ? t->opts.provider.transcript_dir(t->opts.cwd, nullptr) : std::nullopt;
    t->pinned_path = t->opts.pinned_transcript_path;
    if (t->opts.provider.name == "grok") t->grok_decoder.emplace(preview_json);
    if (t->opts.on_authoritative_transcript_path) {
        t->path_report = std::make_unique<TranscriptPathReport>(
            t->opts.on_authoritative_transcript_path, [](const std::string& message) { write_stderr(message + "\n"); });
    }
    t->started_at = now_ms();
    t->last_progress_at = now_ms();
    if (t->opts.expected_codex_thread_id) {
        const std::string trimmed = str::trim(*t->opts.expected_codex_thread_id);
        if (!trimmed.empty()) t->bound_session_id = trimmed;
    }
    if (!t->bound_session_id && t->opts.provider.uses_filename_session_lock && t->opts.provider.extract_session_id) {
        t->bound_session_id = t->opts.provider.extract_session_id(t->opts.session_id);
    }
    t->ask_user_question_enabled = provider_supports_ask_user_question(t->opts.provider);

    if (t->opts.provider.name == "agy" && t->opts.agy_launch) {
        AgyTranscriptOptions agy;
        agy.launch = t->opts.agy_launch;
        agy.cwd = t->opts.cwd;
        agy.send = [t](const TranscriptFrameInput& frame) { t->send_frame(frame.kind, frame.payload); };
        agy.on_user_message = t->opts.on_user_message;
        agy.is_session_active = t->opts.is_session_active;
        agy.warn = [](const std::string& message) { write_stderr("lictor: " + message + "\n"); };
        return start_agy_transcript(std::move(agy));
    }

    // provider.transcriptDir が null を返す provider (Gemini 等) は no-op handle.
    if (!t->dir) {
        TranscriptTailHandle h;
        h.stop = [t] { t->stopped = true; };
        h.get_session_uuid = [] { return std::optional<std::string>(); };
        h.get_claude_session_id = [] { return std::optional<std::string>(); };
        h.get_transcript_path = [] { return std::optional<std::string>(); };
        h.read_recent = [](double limit, bool raw) { return read_recent_from_file(std::nullopt, limit, raw); };
        h.force_rediscover = [] { return RediscoverResult{false, std::nullopt}; };
        return h;
    }

    if (t->opts.expected_codex_originator) {
        const std::string trimmed = str::trim(*t->opts.expected_codex_originator);
        if (!trimmed.empty()) t->expected_originator = trimmed;
    }

    // Start promptly so an already-written transcript is relayed without waiting
    // for the first polling interval; subsequent polls retain the normal cadence.
    rt::spawn([t] {
        try {
            t->poll_once();
        } catch (...) {
        }
    });
    t->timer = rt::set_interval(POLL_INTERVAL_MS, [t] {
        try {
            t->poll_once();
        } catch (...) {
        }
    });

    TranscriptTailHandle h;
    h.stop = [t] {
        rt::JsScope js;
        t->stop();
    };
    h.get_session_uuid = [t] {
        rt::JsScope js;
        return t->get_session_uuid();
    };
    h.get_claude_session_id = h.get_session_uuid;
    h.get_transcript_path = [t] {
        rt::JsScope js;
        return t->jsonl_path;
    };
    h.read_recent = [t](double limit, bool raw) {
        rt::JsScope js;
        return read_recent_from_file(t->jsonl_path, limit, raw);
    };
    h.force_rediscover = [t] {
        rt::JsScope js;
        return t->recover_relay(true);
    };
    return h;
}

}  // namespace lictor
