// Domain: transcript-observation
#pragma once
// src/transcript-path-report.ts — coalesced, acknowledged delivery of the
// currently bound transcript path.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lictor {

class TranscriptPathReport {
public:
    // send: blocking (await); throws on failure. now: Date.now by default.
    TranscriptPathReport(std::function<void(const std::string& path)> send,
                         std::function<void(const std::string& message)> diagnostic,
                         std::function<std::int64_t()> now = {});

    void offer(const std::string& path);
    // Called by the existing tail poll, including when no new bytes arrive.
    void flush();
    void stop();

    struct State;

private:
    std::shared_ptr<State> s_;
};

}  // namespace lictor
