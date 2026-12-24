// Domain: bridge-attach
// src/attach/attach-registry.ts
#include "lictor/attach/attach_registry.hpp"

#include <cmath>
#include <stdexcept>

#include "lictor/attach/attach_policy.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/session_dir.hpp"

namespace lictor::attach {

namespace {

namespace np = node_path::native;

bool safe_integer(const Json* v) {
    if (!v || !v->is_number()) return false;
    const double n = v->as_number();
    return std::isfinite(n) && std::floor(n) == n && std::fabs(n) <= 9007199254740991.0;
}

bool is_string(const Json* v) { return v && v->is_string(); }

std::optional<AttachRecord> as_record(const Json& v) {
    if (!v.is_object()) return std::nullopt;
    const Json* sid = v.find("claude_session_id");
    const Json* cpid = v.find("claude_pid");
    const Json* lpid = v.find("lictor_pid");
    const Json* port = v.find("port");
    const Json* csid = v.find("concordia_session_id");
    const Json* cwd = v.find("cwd");
    const Json* started = v.find("started_at");
    if (!is_string(sid) || !safe_integer(cpid) || !safe_integer(lpid) || !safe_integer(port) ||
        !(port->as_number() > 0 && port->as_number() < 65536) || !csid || !(csid->is_null() || csid->is_string()) ||
        !is_string(cwd) || !is_string(started)) {
        return std::nullopt;
    }
    AttachRecord r;
    r.claude_session_id = sid->as_string();
    r.claude_pid = static_cast<std::int64_t>(cpid->as_number());
    r.lictor_pid = static_cast<std::int64_t>(lpid->as_number());
    r.port = static_cast<int>(port->as_number());
    if (csid->is_string()) r.concordia_session_id = csid->as_string();
    r.cwd = cwd->as_string();
    r.started_at = started->as_string();
    return r;
}

}  // namespace

Json attach_record_json(const AttachRecord& r) {
    return Json::object({{"claude_session_id", r.claude_session_id},
                         {"claude_pid", static_cast<double>(r.claude_pid)},
                         {"lictor_pid", static_cast<double>(r.lictor_pid)},
                         {"port", r.port},
                         {"concordia_session_id", r.concordia_session_id ? Json(*r.concordia_session_id) : Json(nullptr)},
                         {"cwd", r.cwd},
                         {"started_at", r.started_at}});
}

std::optional<std::string> resolve_attach_dir(const AttachDirInput& input) {
    const auto resolved =
        resolve_session_root({input.env, input.cwd, input.home ? *input.home : platform::home_dir()});
    if (!resolved.ok) return std::nullopt;
    return np::join({resolved.workspace_root, ".lictor", "attached"});
}

void prepare_attach_dir(const std::string& dir) { prepare_sessions_root(dir); }

std::optional<std::string> attach_record_path(const std::string& dir, const std::string& claude_session_id) {
    if (!is_valid_claude_session_id(claude_session_id)) return std::nullopt;
    return np::join({dir, claude_session_id + ".json"});
}

std::optional<std::string> attach_log_path(const std::string& dir, const std::string& claude_session_id) {
    if (!is_valid_claude_session_id(claude_session_id)) return std::nullopt;
    return np::join({dir, claude_session_id + ".log"});
}

void write_attach_record(const std::string& dir, const AttachRecord& record) {
    const auto path = attach_record_path(dir, record.claude_session_id);
    if (!path) throw std::runtime_error("invalid claude session id");
    const std::string tmp = *path + "." + std::to_string(proc::self_pid()) + ".tmp";
    fsx::write_text(tmp, js::stringify(attach_record_json(record), 2));
    fsx::rename(tmp, *path);
}

std::optional<AttachRecord> read_attach_record(const std::string& dir, const std::string& claude_session_id) {
    const auto path = attach_record_path(dir, claude_session_id);
    if (!path) return std::nullopt;
    const auto raw = fsx::read_text(*path);
    if (!raw) return std::nullopt;
    const auto parsed = js::parse(*raw);
    if (!parsed) return std::nullopt;
    auto record = as_record(*parsed);
    if (!record || record->claude_session_id != claude_session_id) return std::nullopt;
    return record;
}

void remove_attach_record(const std::string& dir, const std::string& claude_session_id, std::int64_t lictor_pid) {
    const auto current = read_attach_record(dir, claude_session_id);
    if (!current || current->lictor_pid != lictor_pid) return;
    if (const auto path = attach_record_path(dir, claude_session_id)) fsx::remove_all(*path);
}

bool is_pid_alive(std::int64_t pid) {
    if (pid <= 0 || pid > 9007199254740991LL) return false;
    if (pid > 0x7fffffff) return false;  // process.kill rejects a pid that is not an int32
    return proc::pid_alive(static_cast<int>(pid));
}

std::optional<AttachRecord> read_live_attach_record(const std::string& dir, const std::string& claude_session_id,
                                                    const std::function<bool(std::int64_t)>& alive) {
    auto record = read_attach_record(dir, claude_session_id);
    if (!record) return std::nullopt;
    const bool ok = alive ? alive(record->lictor_pid) : is_pid_alive(record->lictor_pid);
    return ok ? record : std::nullopt;
}

}  // namespace lictor::attach
