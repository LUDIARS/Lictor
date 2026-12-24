// Domain: transcript-observation
// src/agy-transcript.ts
#include "lictor/agy_transcript.hpp"

#include <cmath>
#include <deque>
#include <set>

#include "lictor/agy_binding.hpp"
#include "lictor/agy_database.hpp"
#include "lictor/agy_pty.hpp"
#include "lictor/agy_turns.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {

constexpr std::int64_t BATCH_SIZE = 32;
constexpr std::size_t RECENT_LIMIT = 500;
constexpr std::int64_t UNBOUND_GRACE_MS = 15'000;

bool same(const std::optional<AgyConversation>& a, const std::optional<AgyConversation>& b) {
    if (!a || !b) return !a && !b;
    return a->id == b->id && a->path == b->path && a->presence_identity == b->presence_identity;
}

struct AgyState : std::enable_shared_from_this<AgyState> {
    AgyTranscriptOptions opts;
    std::string root;
    std::unique_ptr<AgyConversationLog> log;
    AgyTerminalStatus status;
    std::deque<TranscriptFrameInput> recent;
    std::set<std::string> observed_ids;
    double total = 0;
    std::optional<AgyConversation> conversation;
    AgyTurns turns{0};
    bool working = false;
    bool terminal_reports_progress = false;
    std::optional<std::int64_t> terminal_done_at;
    bool stopped = false;
    bool in_flight = false;
    bool warned = false;
    std::optional<std::int64_t> active_since;
    rt::TimerId timer = 0;

    std::optional<AgyConversation> resolve_conversation() {
        const auto scan = log->scan();
        if (!scan.caught_up) return std::nullopt;
        if (conversation) {
            const auto presence = read_presence(root, conversation->id);
            if (scan.id != conversation->id || !presence || presence->identity != conversation->presence_identity) {
                conversation.reset();
                turns = AgyTurns(opts.launch->spawned_at);
                recent.clear();
                total = 0;
            }
        }
        // The private log can name a successor after /new; an overwritten workspace
        // cache by itself can never change the selected conversation.
        if (!conversation && scan.id && !scan.id->empty() && !observed_ids.count(*scan.id)) {
            conversation = bind_agy_conversation(root, opts.cwd, scan.id, opts.launch->spawned_at);
            if (conversation) observed_ids.insert(*scan.id);
        }
        return conversation;
    }

    void warn_if_unbound(std::int64_t now) {
        if (!warned && active_since && now - *active_since >= UNBOUND_GRACE_MS) {
            warned = true;
            opts.warn(
                "agy transcript relay is waiting for the session log, matching workspace and an active SQLite "
                "conversation");
        }
    }

    // The part of poll() that runs before its first await, then the sends on
    // another thread (so a PTY-data caller of tick() never blocks on network).
    void poll() {
        const std::int64_t now = rt::now_ms();
        if (!opts.is_session_active || opts.is_session_active() != false) {
            if (!active_since) active_since = now;
        }
        std::vector<TranscriptFrameInput> frames;
        try {
            const auto bound = resolve_conversation();
            if (bound) {
                const auto rows = read_agy_rows(bound->path, turns.cursor, BATCH_SIZE + 1);
                // The writer may have stopped or switched while the SQLite snapshot was read.
                if (!same(resolve_conversation(), bound)) {
                    in_flight = false;
                    return;
                }
                frames = turns.consume(rows, BATCH_SIZE, now, terminal_done_at, !terminal_reports_progress);
                if (frames.empty()) {
                    warned = false;
                    in_flight = false;
                    return;
                }
                auto self = shared_from_this();
                rt::spawn([self, frames = std::move(frames), now] {
                    bool ok = true;
                    try {
                        for (const auto& frame : frames) {
                            self->recent.push_back(frame);
                            self->total++;
                            if (self->recent.size() > RECENT_LIMIT) self->recent.pop_front();
                            const Json* role = frame.payload.is_object() ? frame.payload.find("role") : nullptr;
                            if (role && role->is_string() && role->as_string() == "user" && self->opts.on_user_message)
                                self->opts.on_user_message();
                            self->opts.send(frame);
                        }
                        self->warned = false;
                    } catch (...) {
                        ok = false;
                    }
                    if (!ok) {
                        try {
                            self->warn_if_unbound(now);
                        } catch (...) {
                            // The PTY may be shutting down when a diagnostic is written.
                        }
                    }
                    self->in_flight = false;
                });
                return;
            }
        } catch (...) {
            // The cache, lock and SQLite schema appear asynchronously. Fail closed and retry.
        }
        try {
            warn_if_unbound(now);
        } catch (...) {
            // The PTY may be shutting down when a diagnostic is written.
        }
        in_flight = false;
    }

    void tick() {
        if (stopped || in_flight) return;
        in_flight = true;
        poll();
    }
};

}  // namespace

TranscriptTailHandle start_agy_transcript(AgyTranscriptOptions options) {
    rt::JsScope js;
    auto s = std::make_shared<AgyState>();
    s->opts = std::move(options);
    s->root = s->opts.root ? *s->opts.root
                           : node_path::native::join({platform::home_dir(), ".gemini", "antigravity-cli"});
    s->log = std::make_unique<AgyConversationLog>(s->opts.launch->log_path);
    s->turns = AgyTurns(s->opts.launch->spawned_at);

    s->timer = rt::set_interval(s->opts.poll_ms.value_or(300), [s] { s->tick(); });

    TranscriptTailHandle h;
    h.observe_terminal = [s](const std::string& data) {
        rt::JsScope js;
        s->status.push(data, [&](const AgyTerminalState& state) {
            if (state == "working") {
                s->terminal_reports_progress = true;
                s->terminal_done_at.reset();
                s->working = true;
            } else if (state == "done" && s->working) {
                s->working = false;
                s->terminal_done_at = rt::now_ms();
                s->tick();
            } else if (state == "error" || state == "blocked") {
                s->terminal_reports_progress = true;
                if (state == "error") s->working = false;
                s->terminal_done_at.reset();
            }
        });
    };
    h.stop = [s] {
        rt::JsScope js;
        s->stopped = true;
        rt::clear_timer(s->timer);
    };
    h.get_session_uuid = [s] {
        rt::JsScope js;
        return s->conversation ? std::optional<std::string>(s->conversation->id) : std::nullopt;
    };
    h.get_claude_session_id = h.get_session_uuid;
    h.get_transcript_path = [s] {
        rt::JsScope js;
        return s->conversation ? std::optional<std::string>(s->conversation->path) : std::nullopt;
    };
    h.force_rediscover = [s] {
        rt::JsScope js;
        s->tick();
        return RediscoverResult{s->conversation.has_value(),
                                s->conversation ? std::optional<std::string>(s->conversation->path) : std::nullopt};
    };
    h.read_recent = [s](double limit, bool raw) {
        rt::JsScope js;
        // recent.slice(-Math.max(1, Math.min(limit, RECENT_LIMIT)))
        const double n = std::max(1.0, std::min(limit, static_cast<double>(RECENT_LIMIT)));
        std::size_t take = s->recent.size();
        if (!std::isnan(limit)) take = std::min(take, static_cast<std::size_t>(std::trunc(n)));
        std::vector<Frame> frames(s->recent.end() - static_cast<std::ptrdiff_t>(take), s->recent.end());
        TranscriptReadResult r;
        r.path = s->conversation ? std::optional<std::string>(s->conversation->path) : std::nullopt;
        r.available = s->conversation.has_value();
        r.total_lines = s->total;
        r.returned = static_cast<double>(frames.size());
        if (raw) {
            std::vector<Json> lines;
            for (const auto& f : frames) lines.push_back(frame_to_json(f));
            r.lines = std::move(lines);
        } else {
            r.frames = std::move(frames);
        }
        return r;
    };
    return h;
}

}  // namespace lictor
