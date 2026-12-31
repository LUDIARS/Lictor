// Domain: test-support
// Parity + sidecar tests for the C++ prototype. No framework: ctest runs this
// binary and a non-zero exit fails the build.
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <sstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include "lictor/fs_rpc.hpp"
#include "lictor/fs_stat.hpp"
#include "lictor/js_json.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/osc.hpp"
#include "lictor/platform.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"
#include "lictor/sidecar.hpp"
#include "lictor/terminal.hpp"
#include "lictor/text.hpp"
#include "lictor/transcript_tail.hpp"
#include "lictor/version.hpp"
#include "portus/event_loop.hpp"
#include "portus/http.hpp"
#include "portus/json.hpp"
#include "portus/net.hpp"
#include "check.hpp"
#include "test_service_operation.hpp"
#include "test_handled_events.hpp"
#include "test_launch_stages.hpp"
#include "test_work_chains.hpp"
#include "test_link_pipe.hpp"
#include "test_permission_answer.hpp"
#include "test_session_registry.hpp"
#include "test_session_secret.hpp"

using lictor::tests::check;

namespace {

std::string base64_decode(const std::string& in) {
    static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = -8;
    for (char c : in) {
        if (c == '=') break;
        const auto pos = chars.find(c);
        if (pos == std::string::npos) continue;
        val = (val << 6) + static_cast<int>(pos);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

std::string hex(const std::string& s) {
    std::string out;
    char b[4];
    for (unsigned char c : s) {
        std::snprintf(b, sizeof b, "%02x", c);
        out += b;
    }
    return out;
}

void parity_cases(const char* path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    const auto cases = portus::Json::parse(ss.str());
    check(!cases.items().empty(), "fixture has cases");
    int i = 0;
    for (const auto& c : cases.items()) {
        const std::string in = base64_decode(c.at("input").as_string());
        const std::string tag = "case " + std::to_string(i++) + " [" + hex(in).substr(0, 40) + "]";
        auto expect = [&](const char* field, const std::string& got) {
            const std::string want = base64_decode(c.at(field).as_string());
            check(got == want, tag + " " + field + ": got " + hex(got).substr(0, 60) + " want " + hex(want).substr(0, 60));
        };
        expect("title", lictor::sanitize_title(in));
        expect("rename", lictor::sanitize_rename_arg(in));
        expect("keys", lictor::sanitize_key_seq(in));
        const auto slash = lictor::sanitize_slash_cmd(in);
        if (c.at("slash").is_null()) {
            check(!slash.has_value(), tag + " slash: expected null");
        } else {
            check(slash.has_value() && *slash == base64_decode(c.at("slash").as_string()), tag + " slash");
        }
    }
}

portus::Json load_json(const char* path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return portus::Json::parse(ss.str());
}

void node_cases(const char* path) {
    namespace np = lictor::node_path;
    const auto cases = load_json(path);
    auto eq = [](const std::string& got, const std::string& want, const std::string& what) {
        check(got == want, what + ": got [" + got + "] want [" + want + "]");
    };
    for (const auto& c : cases.at("normalize").items())
        eq(np::normalize(c.items()[0].as_string()), c.items()[1].as_string(), "normalize " + c.items()[0].as_string());
    for (const auto& c : cases.at("dirname").items())
        eq(np::dirname(c.items()[0].as_string()), c.items()[1].as_string(), "dirname " + c.items()[0].as_string());
    for (const auto& c : cases.at("resolve").items())
        eq(np::resolve("/cwd/sub", {c.items()[0].as_string()}), c.items()[1].as_string(), "resolve " + c.items()[0].as_string());
    for (const auto& c : cases.at("relative").items())
        eq(np::relative("/cwd", c.items()[0].as_string(), c.items()[1].as_string()), c.items()[2].as_string(),
           "relative " + c.items()[0].as_string() + " -> " + c.items()[1].as_string());
    for (const auto& c : cases.at("join").items()) {
        std::vector<std::string> parts;
        for (const auto& p : c.items()[0].items()) parts.push_back(p.as_string());
        eq(np::join(parts), c.items()[1].as_string(), "join");
    }
    {
        // path.win32 with a pinned Windows cwd and per-drive cwd env.
        namespace w = lictor::node_path::win32;
        const auto& win = cases.at("win32");
        const std::string cwd = win.at("cwd").as_string();
        const auto& drive = win.at("driveCwd");
        const lictor::node_path::DriveCwdLookup drive_cwd = [&](const std::string& key) {
            return drive.find(key) ? drive.at(key).as_string() : std::string();
        };
        auto strs = [](const portus::Json& arr) {
            std::vector<std::string> out;
            for (const auto& p : arr.items()) out.push_back(p.as_string());
            return out;
        };
        for (const auto& c : win.at("isAbsolute").items())
            check(w::is_absolute(c.items()[0].as_string()) == c.items()[1].as_bool(),
                  "win32 isAbsolute " + c.items()[0].as_string());
        for (const auto& c : win.at("normalize").items())
            eq(w::normalize(c.items()[0].as_string()), c.items()[1].as_string(), "win32 normalize " + c.items()[0].as_string());
        for (const auto& c : win.at("dirname").items())
            eq(w::dirname(c.items()[0].as_string()), c.items()[1].as_string(), "win32 dirname " + c.items()[0].as_string());
        for (const auto& c : win.at("resolve").items()) {
            const auto parts = strs(c.items()[0]);
            std::string label;
            for (const auto& p : parts) label += "[" + p + "]";
            eq(w::resolve(cwd, parts, drive_cwd), c.items()[1].as_string(), "win32 resolve " + label);
        }
        for (const auto& c : win.at("relative").items())
            eq(w::relative(cwd, c.items()[0].as_string(), c.items()[1].as_string(), drive_cwd), c.items()[2].as_string(),
               "win32 relative " + c.items()[0].as_string() + " -> " + c.items()[1].as_string());
        for (const auto& c : win.at("join").items()) {
            const auto parts = strs(c.items()[0]);
            std::string label;
            for (const auto& p : parts) label += "[" + p + "]";
            eq(w::join(parts), c.items()[1].as_string(), "win32 join " + label);
        }
        for (const auto& c : win.at("lower").items()) {
            const auto got = lictor::decode_utf8_lossy(w::js_to_lower(c.items()[0].as_string()));
            const auto want = lictor::decode_utf8_lossy(c.items()[1].as_string());
            std::string diff;
            for (std::size_t k = 0; k < std::max(got.size(), want.size()); ++k) {
                const char32_t g = k < got.size() ? got[k] : 0, wt = k < want.size() ? want[k] : 0;
                if (g != wt) {
                    char buf[48];
                    std::snprintf(buf, sizeof buf, " @%zu got U+%04X want U+%04X", k, static_cast<unsigned>(g),
                                  static_cast<unsigned>(wt));
                    diff = buf;
                    break;
                }
            }
            check(diff.empty(), "win32 toLowerCase" + diff);
        }
    }
    for (const auto& c : cases.at("number").items())
        eq(lictor::js_number_to_string(c.items()[0].as_number()), c.items()[1].as_string(), "number");
    for (const auto& c : cases.at("quote").items())
        eq(lictor::js_quote(c.items()[0].as_string()), c.items()[1].as_string(), "quote");
    for (const auto& c : cases.at("stringify").items())
        eq(lictor::js_stringify(c.items()[0], static_cast<int>(c.items()[1].as_number())), c.items()[2].as_string(), "stringify");
    // Array-index keys move to the front in ascending order, as in a JS object.
    eq(lictor::js_stringify(portus::Json::parse(R"({"b":1,"2":2,"a":3,"10":4,"01":5,"1":6})")),
       R"({"1":6,"2":2,"10":4,"b":1,"a":3,"01":5})", "index keys first");
}

void number_conversions() {
    using lictor::parse_int;
    check(parse_int<int>("07") == 7 && parse_int<int>("-5") == -5, "parse_int reads a whole decimal");
    check(!parse_int<int>("") && !parse_int<int>("+5") && !parse_int<int>("5x") && !parse_int<int>("99999999999"),
          "parse_int rejects empty, sign, trailing text and overflow");
    check(lictor::checked_narrow<int>(std::size_t{3}) == 3, "checked_narrow keeps the value");
    bool threw = false;
    try {
        (void)lictor::checked_narrow<unsigned char>(std::size_t{256});
    } catch (const std::range_error&) {
        threw = true;
    }
    check(threw, "checked_narrow throws when the value does not fit");

    // Exponents on both sides go through parse_int after to_chars.
    check(lictor::js_number_to_string(1e21) == "1e+21", "positive exponent");
    check(lictor::js_number_to_string(1.5e-7) == "1.5e-7", "negative exponent");

    using lictor::rt::parse_iso_ms;
    check(parse_iso_ms("1970-01-01T09:00:00+09:00") == 0 && parse_iso_ms("1969-12-31T19:30:00-04:30") == 0,
          "parse_iso_ms applies the offset");
    check(!parse_iso_ms("1970-01-01T09:00:00+0a:00") && !parse_iso_ms("1970-01-01T09:00:00+09: 0"),
          "parse_iso_ms rejects an offset with other characters");
}

void file_helpers() {
    namespace fsx = lictor::fsx;
    namespace np = lictor::node_path::native;
    const std::string dir = np::join({fsx::tmp_dir(), "lictor-tests 日本語-" + lictor::str::uuid()});
    fsx::mkdirp(dir);
    const std::string file = np::join({dir, "状態.txt"});

    fsx::write_atomic(file, "first");
    fsx::write_atomic(file, "二回目");
    check(fsx::read_text(file) == "二回目", "write_atomic replaces the content");
    check(fsx::list_dir(dir).size() == 1, "write_atomic leaves no temp file");
    // A directory cannot be replaced by a file: the call fails and nothing is left behind.
    const std::string sub = np::join({dir, "sub"});
    fsx::mkdirp(np::join({sub, "child"}));
    bool threw = false;
    try {
        fsx::write_atomic(sub, "x");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw && fsx::is_dir(sub) && fsx::list_dir(dir).size() == 2, "a failed write_atomic keeps the target");

    const std::string lock = np::join({dir, "claim.lock"});
    check(fsx::create_exclusive(lock, "me") && !fsx::create_exclusive(lock, "you"), "create_exclusive succeeds once");
    check(fsx::read_text(lock) == "me", "create_exclusive keeps the first owner");

    const auto st = fsx::stat_path(file);
    check(st && st->is_file && !st->is_dir && st->size == 9 && st->identity == fsx::stat_path(file)->identity,
          "stat_path reads size and a stable identity");
    check(!fsx::stat_path(np::join({dir, "missing"})), "stat_path of a missing file is empty");
    const auto ls = fsx::lstat_file(file);
    check(ls && ls->is_file && !ls->ino.empty() && !fsx::lstat_file(np::join({dir, "missing"})), "lstat_file");
    fsx::remove_all(dir);
}

// Reads for a remote caller end in time, keep to a size and stay inside the working folder.
void bounded_reads() {
    namespace fsx = lictor::fsx;
    namespace np = lictor::node_path::native;
    const std::string dir = np::join({fsx::tmp_dir(), "lictor-reads-" + lictor::str::uuid()});
    const std::string work = np::join({dir, "work"});
    fsx::mkdirp(work);
    fsx::write_atomic(np::join({dir, "outside.txt"}), "needle outside");
    fsx::write_atomic(np::join({work, "a.txt"}), "first\nneedle here\n");

    const auto hits = [&](const std::string& pattern, lictor::FsGrepOptions o = {}) { return lictor::fs_grep(work, pattern, o); };
    lictor::Json found = hits("needle\\s+h");
    check(found.at("hits").items().size() == 1 && found.at("hits").items()[0].at("line").as_number() == 2 &&
              found.at("truncated") == lictor::Json(false),
          "a search finds the line");

    // A minified file: std::regex would recurse once per character.
    fsx::write_atomic(np::join({work, "min.js"}), std::string(500'000, 'a') + "needle");
    found = hits("(a|b)*needle");
    check(found.at("hits").items().empty() == false && found.at("truncated") == lictor::Json(true),
          "a long line is searched only at its start, and the answer says so");

    fsx::write_atomic(np::join({work, "slow.txt"}), std::string(60, 'x') + "!");
    lictor::FsGrepOptions quick;
    quick.deadline_ms = 200;
    const auto start = std::chrono::steady_clock::now();
    found = hits("^(x+x+)+y$", quick);
    check(found.at("truncated") == lictor::Json(true) && std::chrono::steady_clock::now() - start < std::chrono::seconds(3),
          "a pattern that backtracks forever stops at the deadline");

    check(lictor::fs_read(work, "../outside.txt").find("error") != nullptr, "a path out of the folder is refused");
    std::error_code ec;
    std::filesystem::create_symlink(lictor::platform::to_fs_path(np::join({dir, "outside.txt"})),
                                    lictor::platform::to_fs_path(np::join({work, "link.txt"})), ec);
    if (!ec) {  // Windows needs a privilege to make links
        const lictor::Json read = lictor::fs_read(work, "link.txt");
        check(read.find("content") == nullptr && read.at("error").as_string() == "path escapes cwd", "a link out of the folder is refused");
    }
    check(lictor::fs_read(work, "a.txt").find("content") != nullptr, "a file in the folder is read");
    check(lictor::fs_read(work, "missing.txt").at("error").as_string().starts_with("ENOENT"), "a missing file is still ENOENT");
    fsx::remove_all(dir);

    lictor::TranscriptReadResult recent;
    recent.lines = std::vector<lictor::Json>{lictor::Json("oldest"), lictor::Json(std::string(50, 'm')), lictor::Json("newest")};
    recent.returned = 3;
    lictor::keep_newest(recent, 70);
    check(recent.lines->size() == 2 && recent.returned == 2 && recent.truncated && recent.lines->back() == lictor::Json("newest"),
          "a transcript answer drops its oldest lines");
    lictor::keep_newest(recent, 1000);
    check(recent.lines->size() == 2, "a small transcript answer is kept whole");
}

void process_helpers() {
    namespace proc = lictor::proc;
    const bool win = lictor::platform::is_windows();
    check(proc::signal_name(15) == "SIGTERM" && proc::signal_name(12345) == "12345", "signal_name");
    check(proc::which(win ? "cmd" : "sh").has_value(), "which finds the shell on PATH");
    check(!proc::which("lictor-no-such-command"), "which returns nothing for an unknown command");
    const auto r = win ? proc::run("cmd", {"/d", "/c", "echo", "ok"}) : proc::run("sh", {"-c", "echo ok"});
    check(r.status == 0 && lictor::str::trim(r.out) == "ok", "run captures stdout");
    check(proc::run("lictor-no-such-command", {}).error.has_value(), "run reports ENOENT as an error");
}

void sidecar_routes() {
    std::mutex mu;
    std::string typed;

    // 1) Not wrapping (no pty writer): rename/keys must answer 503.
    {
        auto ctx = std::make_shared<lictor::SidecarContext>();
        const auto sidecar = lictor::start_sidecar(ctx);
        const std::string base = "http://127.0.0.1:" + std::to_string(sidecar->port);
        portus::FetchRequest post;
        post.method = "POST";
        post.body = R"({"text":"x"})";
        check(portus::fetch(base + "/v1/rename", post).status == 503, "rename without pty is 503");
        sidecar->close();
    }

    auto ctx = std::make_shared<lictor::SidecarContext>();
    ctx->pty_writer = [&](const std::string& b) {
        std::lock_guard lock(mu);
        typed.append(b);
    };
    const auto sidecar = lictor::start_sidecar(ctx);
    const std::string base = "http://127.0.0.1:" + std::to_string(sidecar->port);

    auto post = [&](const std::string& path, const std::string& body) {
        portus::FetchRequest req;
        req.method = "POST";
        req.headers.push_back({"content-type", "application/json"});
        req.body = body;
        return portus::fetch(base + path, req);
    };

    const auto health = portus::fetch(base + "/v1/health");
    check(health.status == 200 && portus::Json::parse(health.body).at("ok").as_bool(), "health ok");
    const auto api_health = portus::fetch(base + "/api/health");
    check(api_health.status == 200 && api_health.body == R"({"ok":true,"service":"lictor","version":")" +
                                                             std::string(lictor::kLictorVersion) + "\"}",
          "api health has the shared shape: " + api_health.body);

    check(lictor::osc::sanitize_title("evil\x1b]0;x\x07 title") == "evil]0;x title", "title is sanitized before OSC");

    check(post("/v1/title", R"({"nope":1})").status == 400, "title without text is 400");
    check(post("/v1/title", "{not json").status == 400, "invalid JSON is 400");

    auto r = post("/v1/rename", R"({"text":"//clear\u0000 now "})");
    check(r.status == 200, "rename 200");
    {
        std::lock_guard lock(mu);
        check(typed == "/rename clear now\r", "rename strips leading slash + C0 before typing: " + typed);
        typed.clear();
    }
    check(post("/v1/rename", R"({"text":"/// \u0001 "})").status == 400, "rename empty after sanitize is 400");

    r = post("/v1/keys", R"({"data":"a\u0003b\r"})");
    check(r.status == 200, "keys 200");
    {
        std::lock_guard lock(mu);
        check(typed == "ab\r", "keys drop Ctrl-C");
        typed.clear();
    }

    // Body cap: 64 KiB, answered as the TS does (400 "body too large").
    const std::string big = R"({"text":")" + std::string(70 * 1024, 'a') + R"("})";
    check(post("/v1/title", big).status == 400, "body over 64 KiB is rejected (400)");

    check(lictor::is_loopback_peer("127.0.0.1") && lictor::is_loopback_peer("::1") &&
              lictor::is_loopback_peer("::ffff:127.0.0.1") && !lictor::is_loopback_peer("10.0.0.2"),
          "loopback predicate");

    // Only programs on this PC may call: any Origin, or a Host that is not a loopback name, is refused.
    using lictor::request_refusal;
    check(!request_refusal(std::nullopt, "127.0.0.1:4321") && !request_refusal(std::nullopt, "LocalHost:4321") &&
              !request_refusal(std::nullopt, "localhost"),
          "loopback Host without Origin passes");
    for (const char* host : {"example.test:4321", "127.0.0.1.example.test", "localhost:4321x", "", "[::1]:4321"})
        check(request_refusal(std::nullopt, host) == "host_not_allowed", std::string("Host is refused: ") + host);
    check(request_refusal(std::nullopt, std::nullopt) == "host_not_allowed", "a missing Host is refused");
    for (const char* origin : {"https://example.test", "null", ""})
        check(request_refusal(origin, "127.0.0.1:4321") == "origin_not_allowed", std::string("Origin is refused: ") + origin);
    {
        portus::FetchRequest req;
        req.method = "POST";
        req.headers.push_back({"origin", "https://example.test"});
        req.body = R"({"data":"x"})";
        const auto refused = portus::fetch(base + "/v1/keys", req);
        check(refused.status == 403 && refused.body == R"({"error":"origin_not_allowed"})", "a request with Origin is 403");
        // The wrapped AI also posts with curl and no JSON content type; that stays allowed.
        req.headers = {{"content-type", "application/x-www-form-urlencoded"}};
        check(portus::fetch(base + "/v1/keys", req).status == 200, "a request without Origin passes");
        std::lock_guard lock(mu);
        check(typed == "x", "only the allowed request reaches the pty: " + typed);
    }

    sidecar->close();
}

// A Concordia that takes every request and does not answer until release().
class SilentConcordia {
public:
    SilentConcordia() {
        portus::HttpServerOptions options;
        options.worker_threads = 16;
        const portus::Handler silent = [this](portus::RequestContext&) -> portus::Reply {
            std::unique_lock lock(mu_);
            ++requests_;
            cv_.notify_all();
            cv_.wait(lock, [this] { return released_; });
            return portus::Reply(200, "{}");
        };
        for (const char* path : {"/v1/chat", "/v1/sessions/{id}/event", "/v1/sessions/{id}/permission-request"})
            options.routes.emplace_back("POST", path, silent);
        server_ = std::make_unique<portus::HttpServer>(lictor::rt::loop(), std::move(options));
        port = server_->listen(0, "127.0.0.1");
    }
    ~SilentConcordia() {
        {
            std::lock_guard lock(mu_);
            released_ = true;
        }
        cv_.notify_all();
        server_->close();
    }
    bool wait_requests(int n) {
        std::unique_lock lock(mu_);
        return cv_.wait_for(lock, std::chrono::seconds(5), [&] { return requests_ >= n; });
    }
    int port = 0;

private:
    std::mutex mu_;
    std::condition_variable cv_;
    int requests_ = 0;
    bool released_ = false;
    std::unique_ptr<portus::HttpServer> server_;
};

// How a relay reports what Concordia said, and that it never posts twice.
void relay_failures() {
    std::mutex mu;
    int posts = 0;
    int answer = 200;
    portus::HttpServerOptions options;
    options.routes.emplace_back("POST", "/v1/chat", [&](portus::RequestContext&) -> portus::Reply {
        std::lock_guard lock(mu);
        ++posts;
        return portus::Reply(answer, answer == 200 ? "{\"id\":1}" : "{\"error\":\"attachment_denied\"}");
    });
    portus::HttpServer concordia(lictor::rt::loop(), std::move(options));
    const int port = concordia.listen(0, "127.0.0.1");

    auto ctx = std::make_shared<lictor::SidecarContext>();
    ctx->session_id = "s1";
    lictor::ConcordiaConfig cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(port);
    ctx->concordia = std::make_shared<lictor::ConcordiaClient>(cfg);
    const auto sidecar = lictor::start_sidecar(ctx);
    // "<status> <body> <posts that reached Concordia>"
    const auto send = [&](const std::string& path, const std::string& body, const std::string& method = "POST") {
        const int before = posts;
        portus::FetchRequest req;
        req.method = method;
        if (method == "POST") req.body = body;
        const auto res = portus::fetch("http://127.0.0.1:" + std::to_string(sidecar->port) + path, req);
        return std::to_string(res.status) + " " + res.body + " " + std::to_string(posts - before);
    };
    const std::string chat = R"({"channel":"system","text":"x"})";
    const std::string file = R"({"files":["/tmp/a.txt"]})";

    check(send("/v1/chat", chat) == R"(200 {"id":1} 1)", "a relay passes the answer on");
    check(send("/v1/chat", R"({"channel":"system","text":"x","attachment_paths":["/a",1]})") ==
              R"(400 {"error":"attachment_paths must be an array of strings"} 0)",
          "a bad attachment path is refused, not dropped");
    answer = 404;
    check(send("/v1/chat", chat) == R"(404 {"error":"attachment_denied"} 1)", "a refusal keeps its status and word");
    check(send("/v1/internal/send-file", file) == R"x(502 {"ok":false,"error":"attachment relay failed (HTTP 404)"} 2)x",
          "a refused file is announced as text once: " + send("/v1/internal/send-file", file));
    answer = 500;
    check(send("/v1/chat", chat) == R"(502 {"error":"concordia_outcome_unknown"} 1)", "a server error leaves the outcome unknown");
    check(send("/v1/internal/send-file", file) == R"(502 {"ok":false,"error":"concordia_outcome_unknown"} 1)",
          "a file with an unknown outcome is not announced again");
    check(send("/v1/internal/force-exit", "{oops") == R"(400 {"error":"invalid JSON"} 0)", "force-exit refuses a broken body");
    concordia.close();
    check(send("/v1/chat", chat) == R"(502 {"error":"concordia_unavailable"} 0)", "no connection: " + send("/v1/chat", chat));
    sidecar->close();
}

// Relays that wait on a Concordia that does not answer end by themselves and leave room for the rest.
void relays_do_not_block_the_sidecar() {
    using clock = std::chrono::steady_clock;
    const auto ms_since = [](clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t).count();
    };
    SilentConcordia concordia;
    auto ctx = std::make_shared<lictor::SidecarContext>();
    ctx->session_id = "s1";
    lictor::ConcordiaConfig cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(concordia.port);
    ctx->concordia = std::make_shared<lictor::ConcordiaClient>(cfg);
    ctx->permission_audit = std::make_shared<lictor::PermissionAuditWriter>(
        lictor::PermissionAuditWriter{[](const lictor::PermissionAuditEntry&) {}, std::nullopt});
    const auto sidecar = lictor::start_sidecar(ctx);
    const std::string base = "http://127.0.0.1:" + std::to_string(sidecar->port);
    const auto post = [&](const std::string& path, const std::string& body) {
        portus::FetchRequest req;
        req.method = "POST";
        req.body = body;
        return portus::fetch(base + path, req);
    };

    auto start = clock::now();
    std::vector<std::future<std::string>> relays;
    for (int i = 0; i < 8; ++i)
        relays.push_back(std::async(std::launch::async, [&] { return post("/v1/chat", R"({"channel":"system","text":"x"})").body; }));
    check(concordia.wait_requests(8), "eight relays wait on Concordia");
    const auto asked = clock::now();
    check(portus::fetch(base + "/v1/health").status == 200 && ms_since(asked) < 1000, "health answers while eight relays wait");
    const auto busy = post("/v1/event", R"({"kind":"x"})");
    check(busy.status == 503 && busy.body == R"({"error":"relay_busy"})", "a ninth relay is refused: " + busy.body);
    for (auto& r : relays)
        check(r.get() == R"({"error":"concordia_outcome_unknown"})", "a post without an answer has an unknown outcome");
    check(ms_since(start) < 6000, "a relay ends at its own deadline");

    start = clock::now();
    const auto card = post("/v1/internal/notification", R"({"message":"Claude needs your permission to use Bash"})");
    check(card.status == 200 && ms_since(start) < 1000 && card.body.find("\"posted\":true") != std::string::npos,
          "the notification hook is answered before the card is posted: " + card.body);
    check(concordia.wait_requests(9), "the card is posted");
    sidecar->close();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("usage: lictor_tests <sanitizer-cases.json> <node-cases.json>\n", stderr);
        return 2;
    }
    parity_cases(argv[1]);
    node_cases(argv[2]);
    number_conversions();
    file_helpers();
    bounded_reads();
    process_helpers();
    sidecar_routes();
    relays_do_not_block_the_sidecar();
    relay_failures();
    lictor::tests::permission_answers();
    lictor::tests::service_operations();
    lictor::tests::session_secret_values();
    lictor::tests::session_secret_requests();
    lictor::tests::session_registry_routing();
    lictor::tests::launch_stages();
    lictor::tests::handled_events();
    lictor::tests::work_chains();
    lictor::tests::link_pipe();
    std::printf("%d checks, %d failures\n", lictor::tests::g_checks.load(), lictor::tests::g_failures.load());
    return lictor::tests::g_failures == 0 ? 0 : 1;
}
