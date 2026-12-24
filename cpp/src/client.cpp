// Domain: session-coordination
#include "lictor/client.hpp"

#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "lictor/attach/attach_port.hpp"
#include "lictor/chat_input.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/platform.hpp"
#include "lictor/pr_submit.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"
#include "lictor/structor/worktree_request.hpp"
#include "lictor/task_set_args.hpp"
#include "lictor/task_set_repo.hpp"
#include "lictor/text.hpp"
#include "lictor/version.hpp"
#include "portus/net.hpp"

namespace lictor {

namespace {

// Allow the sidecar's upstream deadline to produce a reply before the CLI gives up.
constexpr int kPrSubmitDeadlineMs = 120'000;
// Each is longer than the sidecar's own wait for the same work, so its answer arrives first.
constexpr int kRequestDeadlineMs = 15'000;
constexpr int kBindDeadlineMs = 40'000;
constexpr int kReviewDeadlineMs = 130'000;
constexpr int kServiceDeadlineMs = 35 * 60 * 1000;  // a restart may build
constexpr int kWorktreeDeadlineMs = 200'000;

bool is_pr_submit_response_loss_code(const std::string& code) {
    return code == "ABORT_ERR" || code == "ECONNRESET" || code == "ETIMEDOUT" || code == "EPIPE" ||
           code == "ERR_STREAM_PREMATURE_CLOSE";
}

// A Node error from http.request (message + error.code).
class RequestError : public std::runtime_error {
public:
    RequestError(const std::string& message, std::string code) : std::runtime_error(message), code(std::move(code)) {}
    std::string code;
};

// The process.exit(n) inside a subcommand: unwinds to run_client.
struct Exit {
    int code;
};

void out(std::string_view s) { platform::write_stdout(s); }
void err(std::string_view s) { platform::write_fd(2, s); }

struct ResponseLite {
    int status = 0;
    std::string body;
};

// Map a Portus fetch failure onto the error Node's http.request would raise.
RequestError node_error(const std::string& port, const std::string& what) {
    if (str::starts_with(what, "cannot connect to "))
        return RequestError("connect ECONNREFUSED 127.0.0.1:" + port, "ECONNREFUSED");
    if (what == "timeout") return RequestError("The operation was aborted", "ABORT_ERR");
    if (what == "connection reset" || what == "connection closed before response" || what == "response truncated" ||
        what == "connection closed while sending")
        return RequestError("socket hang up", "ECONNRESET");
    return RequestError(what, "");
}

ResponseLite request(const std::string& port, const std::string& method, const std::string& path,
                     const std::optional<std::string>& body = std::nullopt,
                     int deadline_ms = kRequestDeadlineMs) {
    portus::FetchRequest fr;
    fr.method = method;
    if (body) {
        fr.headers.push_back({"content-type", "application/json"});
        fr.body = *body;  // Portus sets content-length from the body
    }
    fr.timeout_ms = deadline_ms;
    fr.max_response_bytes = 64 * 1024 * 1024;
    portus::FetchResponse res;
    try {
        rt::Await a;
        res = portus::fetch("http://127.0.0.1:" + port + path, fr);
    } catch (const std::exception& e) {
        throw node_error(port, e.what());
    }
    // Buffer.concat(chunks).toString("utf8")
    return ResponseLite{res.status, encode_utf8(decode_utf8_lossy(res.body))};
}

[[noreturn]] void throw_http(const ResponseLite& r) {
    throw std::runtime_error("HTTP " + std::to_string(r.status) + ": " + r.body);
}

std::string check_post_reply(const ResponseLite& r) {
    if (r.status != 200) throw_http(r);
    return r.body;
}

void post_json(const std::string& port, const std::string& path, const Json& payload) {
    const auto r = request(port, "POST", path, js::stringify(payload));
    if (r.status != 200) throw_http(r);
}

std::string post_json_text(const std::string& port, const std::string& path, const Json& payload,
                           int deadline_ms = kRequestDeadlineMs) {
    return check_post_reply(request(port, "POST", path, js::stringify(payload), deadline_ms));
}

void post_no_body(const std::string& port, const std::string& path) {
    const auto r = request(port, "POST", path);
    if (r.status != 200) throw_http(r);
}

std::string get_text(const std::string& port, const std::string& path) {
    const auto r = request(port, "GET", path);
    if (r.status != 200) throw_http(r);
    return r.body;
}

std::string join_from(std::span<const std::string> v, std::size_t from) {
    std::vector<std::string> rest;
    if (from < v.size()) rest.assign(v.begin() + static_cast<std::ptrdiff_t>(from), v.end());
    return str::join(rest, " ");
}

const std::string* at(std::span<const std::string> v, std::size_t i) { return i < v.size() ? &v[i] : nullptr; }

// usage(): stderr + process.exitCode = 2, then the command returns normally.
int usage(const std::string& message) {
    err("usage: " + message + "\n");
    return 2;
}

int cmd_version(const std::optional<std::string>& port) {
    if (port && !port->empty()) {
        try {
            const std::string reply = get_text(*port, "/v1/version");
            out(reply + "\n");
            return 0;
        } catch (...) {
            // Sidecar exists but version endpoint failed: fall through to local version.
        }
    }
    out(js::stringify(Json::object({{"name", kLictorName}, {"version", kLictorVersion}})) + "\n");
    return 0;
}

int cmd_pr(const std::string& port, std::span<const std::string> rest) {
    const char* kUsage = "lictor cli pr submit [--repo <path>] [--branch <name>]";
    if (rest.empty() || rest[0] != "submit") return usage(kUsage);
    std::string repo = platform::current_dir();
    std::optional<std::string> branch;
    for (std::size_t i = 1; i < rest.size(); ++i) {
        const std::string* next = at(rest, i + 1);
        if (rest[i] == "--repo" && next && !next->empty()) repo = rest[++i];
        else if (rest[i] == "--branch" && next && !next->empty()) branch = rest[++i];
        else return usage(kUsage);
    }
    std::string checkout_branch;
    if (branch) {
        checkout_branch = str::trim(*branch);
    } else {
        checkout_branch = git_checkout_probe().current_branch(str::trim(repo)).value_or("");
    }
    const auto reconcile = [&] {
        return std::runtime_error(
            pr_submission_unknown_message(str::trim(repo), checkout_branch == "HEAD" ? "" : checkout_branch));
    };
    Json payload = Json::object({{"repo_path", repo}});
    if (branch) payload.set("branch", *branch);
    ResponseLite reply;
    try {
        reply = request(port, "POST", "/v1/pr/submit", js::stringify(payload), kPrSubmitDeadlineMs);
    } catch (const RequestError& e) {
        if (!e.code.empty() && is_pr_submit_response_loss_code(e.code)) throw reconcile();
        throw;
    }
    if (is_unknown_pr_submission(reply.status, reply.body)) throw reconcile();
    out(check_post_reply(reply) + "\n");
    return 0;
}

const char* const kWtUsage =
    "lictor cli wt <add <repo> <path> <branch> | remove <path> | prune <repo> | link-deps <worktree> | "
    "branch-remove <repo> <branch>>";

// worktree の作成・片付けを sidecar 経由で Structor に任せる。 断られたら exit 3。
int cmd_worktree(const std::string& port, std::span<const std::string> rest) {
    const auto payload = structor::build_worktree_cli_request(rest, platform::current_dir());
    if (!payload) return usage(kWtUsage);
    const auto reply = request(port, "POST", "/v1/worktree", js::stringify(payload->to_json()), kWorktreeDeadlineMs);
    out(reply.body + "\n");
    if (reply.status == 200) return 0;
    return reply.status == 409 ? 3 : reply.status == 400 ? 2 : 1;
}

int cmd_implement(const std::string& port, std::span<const std::string> rest) {
    const std::string op = rest.empty() ? std::string() : rest[0];
    const bool has_op = !rest.empty();
    const std::vector<std::string> more(rest.begin() + (has_op ? 1 : 0), rest.end());
    if (has_op && op == "begin") {
        const char* kUsage = "lictor cli implement begin [--cwd <path>] --task <text>";
        std::string cwd = platform::current_dir();
        std::string task;
        for (std::size_t i = 0; i < more.size(); ++i) {
            const std::string* next = at(more, i + 1);
            if (more[i] == "--cwd" && next && !next->empty()) cwd = more[++i];
            else if (more[i] == "--task" && next && !next->empty()) task = more[++i];
            else return usage(kUsage);
        }
        if (task.empty()) return usage(kUsage);
        out(post_json_text(port, "/v1/implementation-tools/bind", Json::object({{"cwd", cwd}, {"task", task}}),
                           kBindDeadlineMs) +
            "\n");
        return 0;
    }
    if (has_op && op == "service") {
        const char* kUsage = "lictor cli implement service <code> <start|stop|restart> [--note <text>]";
        const std::string* service_code = at(more, 0);
        const std::string* action = at(more, 1);
        if (!service_code || service_code->empty() || !action ||
            (*action != "start" && *action != "stop" && *action != "restart")) {
            return usage(kUsage);
        }
        std::optional<std::string> note;
        if (more.size() > 2) {
            if (more[2] != "--note" || !at(more, 3) || more[3].empty() || more.size() > 4) return usage(kUsage);
            note = more[3];
        }
        Json payload = Json::object({{"service_code", *service_code}, {"action", *action}});
        if (note && !note->empty()) payload.set("note", *note);
        out(post_json_text(port, "/v1/implementation-tools/service", payload, kServiceDeadlineMs) + "\n");
        return 0;
    }
    if (has_op && op == "review" && more.empty()) {
        out(post_json_text(port, "/v1/implementation-tools/review", Json::object(), kReviewDeadlineMs) + "\n");
        return 0;
    }
    return usage("lictor cli implement <begin|service|review>");
}

int cmd_keys(const std::string& port, std::span<const std::string> rest) {
    const std::string data = str::join(rest, " ");
    if (data.empty()) {
        err("usage: lictor cli keys <data>\n");
        throw Exit{2};
    }
    const std::string reply = post_json_text(port, "/v1/keys", Json::object({{"data", data}}));
    out(reply + "\n");
    return 0;
}

int cmd_answer(const std::string& port, std::span<const std::string> rest) {
    // Number(rest[0]); Number(undefined) is NaN.
    const std::optional<double> n = rest.empty() ? std::nullopt : str::to_number(rest[0]);
    if (!n || !std::isfinite(*n) || std::trunc(*n) != *n || *n < 1) {
        err("usage: lictor cli answer <choice-index (1-based)>\n");
        throw Exit{2};
    }
    bool escape_first = false;
    for (const auto& a : rest)
        if (a == "--escape") escape_first = true;
    Json payload = Json::object({{"choice", *n}});
    if (escape_first) payload.set("escape_first", true);
    const std::string reply = post_json_text(port, "/v1/answer", payload);
    out(reply + "\n");
    return 0;
}

int cmd_slash(const std::string& port, std::span<const std::string> rest) {
    if (rest.empty() || rest[0].empty()) {
        err("usage: lictor cli slash <cmd> [args...]\n");
        throw Exit{2};
    }
    const std::string& cmd = rest[0];
    const std::string args = join_from(rest, 1);
    Json payload = Json::object({{"cmd", cmd}});
    if (!args.empty()) payload.set("args", args);
    const std::string reply = post_json_text(port, "/v1/slash", payload);
    out(reply + "\n");
    return 0;
}

// The TS payload object gets its keys in the order parseTaskSetArgs first
// assigned them (flag order on the command line); resolveTaskSetRepo's
// `{ ...payload, branch }` appends a filled-in branch last.
Json task_set_payload_json(const TaskSetPayload& p, std::span<const std::string> args) {
    std::vector<std::string> order;
    auto note = [&](const char* k) {
        for (const auto& o : order)
            if (o == k) return;
        order.emplace_back(k);
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& tok = args[i];
        if (tok == "--branch" && i + 1 < args.size()) {
            note("branch");
            ++i;
        } else if (tok == "--repo" && i + 1 < args.size()) {
            note("repo");
            ++i;
        } else if (tok == "--desc" && i + 1 < args.size()) {
            note("desc");
            break;
        } else {
            break;
        }
    }
    for (const char* k : {"repo", "branch", "desc"}) note(k);
    Json j = Json::object();
    for (const auto& k : order) {
        if (k == "repo" && p.repo) j.set("repo", *p.repo);
        if (k == "branch" && p.branch) j.set("branch", *p.branch);
        if (k == "desc" && p.desc) j.set("desc", *p.desc);
    }
    return j;
}

int cmd_task(const std::string& port, std::span<const std::string> rest) {
    if (rest.empty() || rest[0] == "get") {
        out(get_text(port, "/v1/lictor/task") + "\n");
        return 0;
    }
    const std::string& op = rest[0];
    if (op != "set") {
        err("lictor cli task: unknown op '" + op +
            "'. Use get | set [--repo <checkout>] [--branch <b>] [--desc <text>].\n");
        throw Exit{2};
    }
    const std::vector<std::string> more(rest.begin() + 1, rest.end());
    const TaskSetParse parsed = parse_task_set_args(more, platform::current_dir());
    if (!parsed.ok) {
        if (parsed.help) {
            out(parsed.usage + "\n");
            return 0;
        }
        err(parsed.error + "\n");
        throw Exit{2};
    }
    const TaskSetRepoResult checked = resolve_task_set_repo(parsed.payload, git_checkout_probe());
    if (!checked.ok) {
        err(checked.error + "\n");
        throw Exit{2};
    }
    const std::string reply = post_json_text(port, "/v1/lictor/task", task_set_payload_json(checked.payload, more));
    out(reply + "\n");
    return 0;
}

// readFileSync(file, "utf8") error message (Node's fs error text).
std::string read_error_message(const std::string& file) {
    if (!fsx::exists(file)) return "ENOENT: no such file or directory, open '" + file + "'";
    if (fsx::is_dir(file)) return "EISDIR: illegal operation on a directory, read";
    return "EACCES: permission denied, open '" + file + "'";
}

int cmd_skill(const std::string& port, std::span<const std::string> rest) {
    const std::string op = rest.empty() ? std::string() : rest[0];
    if (op.empty() || op == "list") {
        out(get_text(port, "/v1/skill") + "\n");
        return 0;
    }
    if (op == "set") {
        const std::string* name = at(rest, 1);
        const std::string* file = at(rest, 2);
        if (!name || name->empty() || !file || file->empty()) {
            err("usage: lictor cli skill set <name> <markdown-file>\n");
            throw Exit{2};
        }
        const auto content = fsx::read_text(*file);
        if (!content) {
            err("lictor cli skill set: cannot read " + *file + ": " + read_error_message(*file) + "\n");
            throw Exit{2};
        }
        post_json(port, "/v1/skill", Json::object({{"name", *name}, {"content", *content}}));
        return 0;
    }
    if (op == "delete" || op == "rm") {
        const std::string* name = at(rest, 1);
        if (!name || name->empty()) {
            err("usage: lictor cli skill delete <name>\n");
            throw Exit{2};
        }
        const auto r = request(port, "DELETE", "/v1/skill/" + str::encode_uri_component(*name));
        out(r.body + "\n");
        if (r.status != 200) throw Exit{1};
        return 0;
    }
    err("lictor cli skill: unknown op '" + op + "'. Use list | set <name> <file> | delete <name>.\n");
    throw Exit{2};
}

int cmd_title(const std::string& port, std::span<const std::string> rest) {
    const std::string text = str::join(rest, " ");
    if (text.empty()) {
        err("usage: lictor cli title <text>\n");
        throw Exit{2};
    }
    post_json(port, "/v1/title", Json::object({{"text", text}}));
    return 0;
}

int cmd_rename(const std::string& port, std::span<const std::string> rest) {
    const std::string text = str::join(rest, " ");
    if (text.empty()) {
        err("usage: lictor cli rename <text>\n");
        throw Exit{2};
    }
    post_json(port, "/v1/rename", Json::object({{"text", text}}));
    return 0;
}

int cmd_chat(const std::string& port, std::span<const std::string> rest) {
    const ChatInput input = resolve_chat_input(rest);
    if (input.error) {
        err("lictor cli chat: " + *input.error + "\n" +
            "usage: lictor cli chat <channel> <text...> | <channel> --text-file <path>\n");
        throw Exit{2};
    }
    const std::string reply =
        post_json_text(port, "/v1/chat", Json::object({{"channel", input.channel}, {"text", input.text}}));
    out(reply + "\n");
    return 0;
}

int cmd_event(const std::string& port, std::span<const std::string> rest) {
    if (rest.empty() || rest[0].empty()) {
        err("usage: lictor cli event <kind> [json-payload]\n");
        throw Exit{2};
    }
    const std::string& kind = rest[0];
    std::optional<Json> payload;
    if (rest.size() > 1 && !rest[1].empty()) {
        try {
            payload = Json::parse(join_from(rest, 1));
        } catch (const std::exception& e) {
            err(std::string("lictor cli event: payload must be valid JSON (") + e.what() + ")\n");
            throw Exit{2};
        }
    }
    Json body = Json::object({{"kind", kind}});
    if (payload) body.set("payload", *payload);  // undefined is dropped by JSON.stringify
    const std::string reply = post_json_text(port, "/v1/event", body);
    out(reply + "\n");
    return 0;
}

int cmd_conflicts(const std::string& port, std::span<const std::string> rest) {
    std::string qs;
    if (!rest.empty() && !rest[0].empty()) qs = "repo=" + str::form_encode(rest[0]);
    if (rest.size() > 1 && !rest[1].empty()) qs += (qs.empty() ? "" : "&") + std::string("branch=") + str::form_encode(rest[1]);
    const std::string path = qs.empty() ? "/v1/conflicts" : "/v1/conflicts?" + qs;
    out(get_text(port, path) + "\n");
    return 0;
}

int dispatch(std::span<const std::string> args) {
    const std::optional<std::string> sub = args.empty() ? std::nullopt : std::optional<std::string>(args[0]);
    const std::vector<std::string> rest(args.begin() + (args.empty() ? 0 : 1), args.end());

    // `lictor cli version` must work without a sidecar.
    if (sub && *sub == "version") return cmd_version(platform::getenv_utf8("LICTOR_PORT"));

    // pty ラップは LICTOR_PORT を渡す。 bridge attach は claude session id から登録ファイルを引く。
    const auto port_opt = attach::resolve_sidecar_port(attach::SidecarPortInput{proc::current_env(), platform::current_dir(), std::nullopt, std::nullopt});
    if (!port_opt || port_opt->empty()) {
        err("lictor cli: LICTOR_PORT not set — this command must run under `lictor claude ...`\n"
            "(or in a Remote Control session that Lictor attached to).\n"
            "Tip: existing Concordia hooks that bypass Lictor will keep working, but get no\n"
            "session integration. Wrap with lictor to enable persona-aware title / chat / stat.\n");
        throw Exit{2};
    }
    const std::string& port = *port_opt;
    const std::string s = sub.value_or("");

    if (sub) {
        if (s == "title") return cmd_title(port, rest);
        if (s == "title-auto") {
            post_no_body(port, "/v1/title/auto");
            return 0;
        }
        if (s == "rename") return cmd_rename(port, rest);
        if (s == "meta") {
            out(get_text(port, "/v1/meta") + "\n");
            return 0;
        }
        if (s == "health") {
            out(get_text(port, "/v1/health") + "\n");
            return 0;
        }
        if (s == "session") {
            out(get_text(port, "/v1/concordia/session") + "\n");
            return 0;
        }
        if (s == "chat") return cmd_chat(port, rest);
        if (s == "event") return cmd_event(port, rest);
        if (s == "conflicts") return cmd_conflicts(port, rest);
        if (s == "skill") return cmd_skill(port, rest);
        if (s == "task") return cmd_task(port, rest);
        if (s == "implement") return cmd_implement(port, rest);
        if (s == "pr") return cmd_pr(port, rest);
        if (s == "wt") return cmd_worktree(port, rest);
        if (s == "state") {
            out(get_text(port, "/v1/lictor/state") + "\n");
            return 0;
        }
        if (s == "slash") return cmd_slash(port, rest);
        if (s == "keys") return cmd_keys(port, rest);
        if (s == "answer") return cmd_answer(port, rest);
        if (s == "enter") return cmd_keys(port, std::array<std::string, 1>{"\r"});
        if (s == "down") return cmd_keys(port, std::array<std::string, 1>{"\x1b[B"});
        if (s == "up") return cmd_keys(port, std::array<std::string, 1>{"\x1b[A"});
        if (s == "esc") return cmd_keys(port, std::array<std::string, 1>{"\x1b"});
        // Convenience shortcuts that map 1:1 onto common Claude Code slash commands.
        if (s == "clear" || s == "compact" || s == "help" || s == "cost" || s == "export" || s == "init" ||
            s == "model") {
            std::vector<std::string> slash{s};
            slash.insert(slash.end(), rest.begin(), rest.end());
            return cmd_slash(port, slash);
        }
    }
    err("lictor cli: unknown subcommand '" + (sub ? s : std::string("(none)")) + "'.\n" +
        "Available: title, title-auto, rename, meta, health, session, chat, event, conflicts, skill, task, "
        "implement, pr, wt, state, slash, keys, answer, version.\n");
    throw Exit{2};
}

}  // namespace

int run_client(std::span<const std::string> args) {
    try {
        return dispatch(args);
    } catch (const Exit& e) {
        return e.code;
    }
}

}  // namespace lictor
