// Domain: transcript-observation
// src/transcript-path-report.ts
#include "lictor/transcript_path_report.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "lictor/rt.hpp"

namespace lictor {

struct TranscriptPathReport::State {
    std::function<void(const std::string&)> send;
    std::function<void(const std::string&)> diagnostic;
    std::function<std::int64_t()> now;
    std::optional<std::string> desired;
    std::optional<std::string> acknowledged;
    bool pending = false;
    bool stopped = false;
    std::int64_t retry_at = 0;
    std::int64_t retry_ms = 1000;
};

TranscriptPathReport::TranscriptPathReport(std::function<void(const std::string& path)> send,
                                           std::function<void(const std::string& message)> diagnostic,
                                           std::function<std::int64_t()> now)
    : s_(std::make_shared<State>()) {
    s_->send = std::move(send);
    s_->diagnostic = std::move(diagnostic);
    s_->now = now ? std::move(now) : std::function<std::int64_t()>([] { return rt::now_ms(); });
}

void TranscriptPathReport::offer(const std::string& path) {
    rt::JsScope js;
    if (s_->stopped) return;
    if (path != s_->desired) {
        s_->desired = path;
        s_->retry_at = 0;
        s_->retry_ms = 1000;
    }
    flush();
}

void TranscriptPathReport::flush() {
    rt::JsScope js;
    auto s = s_;
    if (s->stopped || s->pending || !s->desired || s->desired->empty() || s->desired == s->acknowledged ||
        s->now() < s->retry_at)
        return;
    const std::string path = *s->desired;
    s->pending = true;
    rt::spawn([s, path] {
        try {
            if (!s->stopped) s->send(path);
            s->acknowledged = path;
            s->retry_at = 0;
            s->retry_ms = 1000;
        } catch (...) {
            // Coordinator outages must not stop tailing. Keep the latest desired path for retry.
            s->retry_at = s->now() + s->retry_ms;
            s->retry_ms = std::min<std::int64_t>(30000, s->retry_ms * 2);
            try {
                s->diagnostic("lictor: transcript path report failed; retry pending");
            } catch (...) {
                // A closing stderr/diagnostic sink must not create an unhandled rejection.
            }
        }
        s->pending = false;
    });
}

void TranscriptPathReport::stop() {
    rt::JsScope js;
    s_->stopped = true;
}

}  // namespace lictor
