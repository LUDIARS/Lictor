// Domain: transcript-observation
#pragma once
// src/transcript-tail.ts — tail the wrapped agent's transcript JSONL and relay
// each record to Concordia as transcript-frames (500ms poll, claim files,
// hook-authoritative rebinding, stall recovery).
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/ask_marker.hpp"
#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"
#include "lictor/provider.hpp"
#include "lictor/transcript_sink.hpp"

namespace lictor {

struct AgyLaunch;  // lictor/agy_pty.hpp

// Frame { kind, payload } (same shape as TranscriptFrameInput).
using Frame = TranscriptFrameInput;
// { kind, payload }
Json frame_to_json(const Frame& frame);

// previewJson(value): undefined is passed as Json null (both give "").
using PreviewJson = std::function<std::string(const Json& value)>;

// readRecent / readRecentFromFile result.
// The size of the entries in one answer. Older entries are left out to fit.
inline constexpr std::size_t kMaxTranscriptBytes = 1000 * 1000;

struct TranscriptReadResult {
    std::optional<std::string> path;
    bool available = false;
    double total_lines = 0;
    double returned = 0;
    bool truncated = false;  // older entries were left out to fit kMaxTranscriptBytes
    std::optional<std::vector<Frame>> frames;  // raw=false
    std::optional<std::vector<Json>> lines;    // raw=true
    // { path, available, total_lines, returned, truncated, frames | lines }
    Json to_json() const;
};

struct RediscoverResult {
    bool ok = false;
    std::optional<std::string> path;
};

struct TranscriptTailHandle {
    std::function<void()> stop;
    // Empty = undefined (only the agy relay observes the terminal).
    std::function<void(const std::string& data)> observe_terminal;
    std::function<std::optional<std::string>()> get_session_uuid;
    std::function<std::optional<std::string>()> get_claude_session_id;
    std::function<std::optional<std::string>()> get_transcript_path;
    std::function<TranscriptReadResult(double limit, bool raw)> read_recent;
    std::function<RediscoverResult()> force_rediscover;
};

struct TranscriptTailOptions {
    std::string cwd;
    std::string session_id;
    std::string concordia_base_url;
    http::HeaderProvider concordia_headers;
    ProviderConfig provider;
    std::shared_ptr<AgyLaunch> agy_launch;  // null = undefined / null
    std::optional<std::string> expected_codex_thread_id;
    std::optional<std::string> resumed_codex_thread_id;
    std::optional<double> resume_relay_since_ms;
    std::optional<std::string> expected_codex_originator;
    std::shared_ptr<TranscriptFrameSink> transcript_sink;
    std::function<void(std::exception_ptr error)> on_relay_error;
    std::function<void(const std::string& id)> on_question_open;
    std::function<void(const std::string& id)> on_question_resolved;
    bool ask_marker_enabled = false;
    std::function<void(double question_id, const AskMarker& marker)> on_ask_marker_posted;
    std::function<void(double question_id)> on_picker_question_registered;
    bool ask_user_question_disabled = false;
    std::function<void(const std::string& text)> on_user_reply;
    std::function<void()> on_user_message;
    std::function<void(const std::string& line)> on_line;  // each relayed line, after its frames
    std::optional<std::string> lictor_transcript_state_path;
    // Blocking (await); may throw.
    std::function<void(const std::string& path)> on_authoritative_transcript_path;
    std::optional<std::string> pinned_transcript_path;
    std::function<bool()> is_session_active;
};

// env.LICTOR_DEBUG_TRANSCRIPT === "1"
bool is_transcript_debug_enabled(const proc::Env& env);
bool is_transcript_debug_enabled();

// First line (<= max_bytes) or nullopt when unreadable / cut by the cap.
std::optional<std::string> read_transcript_first_line(const std::string& path, std::size_t max_bytes = 262'144);
// Bytes [start, end); short reads return what was read; nullopt on error / bad range.
std::optional<std::string> read_transcript_range(const std::string& path, double start, double end);
// utimes(claim, now, now), best-effort.
void refresh_claim(const std::string& claim_path);

TranscriptTailHandle start_transcript_tail(TranscriptTailOptions opts);

struct CodexBindCandidate {
    std::string path;
    std::optional<std::string> session_id;
    std::optional<double> mtime_ms;
};
struct CodexBindDecision {
    enum class Action { Bind, Wait, Ambiguous };
    Action action = Action::Wait;
    std::string path;                // Bind
    std::string session_id;          // Bind
    std::vector<std::string> paths;  // Ambiguous
};
CodexBindDecision decide_codex_initial_bind(std::span<const CodexBindCandidate> candidates);

// Leaves out the oldest entries until the rest fit in max_bytes of JSON.
void keep_newest(TranscriptReadResult& r, std::size_t max_bytes);
TranscriptReadResult read_recent_from_file(const std::optional<std::string>& jsonl_path, double limit, bool raw);

// `<path>.lictor-claim` exclusive create. stale_ms nullopt = STALE_CLAIM_MS.
std::optional<std::string> try_claim_jsonl(const std::string& jsonl_path, std::optional<double> stale_ms = std::nullopt,
                                           const std::string& owner_id = "");

std::vector<Frame> line_to_frames(const std::string& line);
std::optional<Frame> line_to_frame(const std::string& line);
// "final_answer" | "commentary" | nullopt (stop_reason not a string; pass nullptr for undefined)
std::optional<std::string> claude_assistant_phase(const Json* stop_reason);
std::optional<std::string> extract_codex_assistant_dedupe_key(const std::string& line);

}  // namespace lictor
