// Domain: bridge-attach
#pragma once
// src/attach/attach-registry.ts: bridge attach registration file
// (<workspace>/.lictor/attached/<claude-session-id>.json).
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor::attach {

struct AttachRecord {
    std::string claude_session_id;
    std::int64_t claude_pid = 0;
    std::int64_t lictor_pid = 0;
    int port = 0;
    std::optional<std::string> concordia_session_id;
    std::string cwd;
    std::string started_at;
};
Json attach_record_json(const AttachRecord& record);  // TS key order

struct AttachDirInput {
    proc::Env env;
    std::string cwd;
    std::optional<std::string> home;  // default os.homedir()
};

// Where registration files live; nullopt when the workspace cannot be resolved.
std::optional<std::string> resolve_attach_dir(const AttachDirInput& input);
// Creates the dir and keeps `.lictor` out of git (prepare_sessions_root). Throws.
void prepare_attach_dir(const std::string& dir);
std::optional<std::string> attach_record_path(const std::string& dir, const std::string& claude_session_id);
std::optional<std::string> attach_log_path(const std::string& dir, const std::string& claude_session_id);
// Temp file + rename. Throws ("invalid claude session id" / fs errors).
void write_attach_record(const std::string& dir, const AttachRecord& record);
std::optional<AttachRecord> read_attach_record(const std::string& dir, const std::string& claude_session_id);
// Removes the record only when lictor_pid wrote it.
void remove_attach_record(const std::string& dir, const std::string& claude_session_id, std::int64_t lictor_pid);
// process.kill(pid, 0); EPERM counts as alive.
bool is_pid_alive(std::int64_t pid);
std::optional<AttachRecord> read_live_attach_record(const std::string& dir, const std::string& claude_session_id,
                                                    const std::function<bool(std::int64_t)>& alive = {});

}  // namespace lictor::attach
