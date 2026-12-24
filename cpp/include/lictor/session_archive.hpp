// Domain: session-coordination
#pragma once
// src/session-archive.ts — session-end snapshot of transcript/state/meta.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/meta.hpp"

namespace lictor {

struct SessionArchiveOptions {
    std::optional<std::string> workspace_root;     // default <stateDir>/../..
    std::string session_id;
    std::optional<std::string> claude_session_id;  // default: read from the session state file
    Meta meta;
    std::vector<std::string> active_repos;
    std::string reason;
    std::optional<std::string> transcript_path;  // default: read from the transcript state file
    std::optional<std::string> state_dir;        // default resolve_active_repos_dir()
    std::optional<std::int64_t> now_ms;          // default Date.now()
};

struct SessionArchiveResult {
    std::string path;
    bool truncated = false;
};

struct CompressedTranscript {
    std::string data;  // gzip bytes
    bool truncated = false;
};

// Throws (unsafe session id, fs failures) like the TS.
SessionArchiveResult archive_session_log(const SessionArchiveOptions& options);
// zlib.gzipSync(source) at the default level (valid gzip; bytes may differ from zlib's).
std::string gzip_sync(std::string_view source);
CompressedTranscript compress_transcript_for_archive(std::string_view source,
                                                     std::size_t max_compressed_bytes = 100ull * 1024 * 1024,
                                                     std::size_t retained_edge_bytes = 50ull * 1024 * 1024);

}  // namespace lictor
