// Domain: context-injection
#pragma once
// src/fs-rpc.ts: cwd-confined filesystem RPC (read / list / grep) for the
// Concordia Web UI. Every operation goes through resolve_safe.
// Results are the JSON the TS returned: either the result object or {error}.
#include <expected>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

// resolveSafe: the absolute path, or the error message. Refuses a path whose links lead out of cwd.
std::expected<std::string, std::string> resolve_safe(const std::string& cwd, const std::string& p);

// fsRead -> {path, bytes, truncated, content} | {error}
Json fs_read(const std::string& cwd, const std::string& p);
// fsList -> {path, entries: [{name, is_dir, size}], truncated} | {error}
Json fs_list(const std::string& cwd, const std::string& p);

struct FsGrepOptions {
    std::optional<std::string> path;
    std::optional<std::string> flags;
    int deadline_ms = 4'000;  // past it: the hits so far, truncated
};
// fsGrep -> {hits: [{file, line, text}], files_scanned, truncated} | {error}. Touches no shared state,
// so a caller may run it without the js lock.
Json fs_grep(const std::string& cwd, const std::string& pattern, const FsGrepOptions& opts = {});

// isFsError (a JSON object carrying "error").
bool is_fs_error(const Json& v);

}  // namespace lictor
