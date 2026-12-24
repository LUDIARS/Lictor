// Domain: transcript-observation
#pragma once
// src/transcript-sink.ts — ordered, acknowledged transcript-frame delivery to
// Concordia (POST /v1/sessions/:id/transcript-frame).
//
// A TS Promise<TranscriptPostResult> is an rt::Deferred here: callers that
// `await sink.post(...)` call .get(); callers that do not await just drop it.
// post() assigns the seq synchronously, so frames keep the order of the calls.
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/rt.hpp"

namespace lictor {

struct TranscriptFrameInput {
    std::string kind;
    Json payload;
};

struct TranscriptPostResult {
    std::int64_t seq = 0;
    bool persisted = false;
};

struct TranscriptPostOptions {
    bool require_persisted = false;
};

// TranscriptFrameSink interface. flush() throws the permanent failure, if any.
class TranscriptFrameSink {
public:
    virtual ~TranscriptFrameSink() = default;
    virtual rt::Deferred<TranscriptPostResult> post(const std::string& kind, const Json& payload,
                                                    const TranscriptPostOptions& options = {}) = 0;
    virtual void flush() = 0;
};

// "transcript_sink_closed" | "transcript_sink_overflow" | "transcript_sink_failed"
// | "transcript_http_error" | "transcript_protocol_error" | "transcript_not_persisted"
class TranscriptSinkError : public std::runtime_error {
public:
    TranscriptSinkError(std::string code, const std::string& message, std::exception_ptr cause = nullptr)
        : std::runtime_error(message), code_(std::move(code)), cause_(std::move(cause)) {}
    const std::string& code() const { return code_; }
    // ErrorOptions.cause (may be null).
    const std::exception_ptr& cause() const { return cause_; }
    const char* name() const { return "TranscriptSinkError"; }

private:
    std::string code_;
    std::exception_ptr cause_;
};

// fetch(url, init) replacement; throw (any exception) for a network failure.
using TranscriptFetchFn = std::function<http::Response(const std::string& url, const http::Request& request)>;

struct OrderedTranscriptSinkOptions {
    std::string base_url;
    std::string session_id;
    http::HeaderProvider get_headers;  // session auth headers, asked for on every attempt
    std::optional<std::int64_t> initial_seq;
    std::optional<int> timeout_ms;     // default 2000
    std::optional<int> max_attempts;   // default 3
    std::optional<int> retry_base_ms;  // default 100
    std::optional<int> max_queue;      // default 1000
    TranscriptFetchFn fetch_fn;        // default: http::request
    std::function<void(int ms)> sleep; // default: rt::sleep_ms
};

// Serializes transcript delivery for one Lictor session. A permanent failure
// poisons the sink so later frames cannot overtake the failed sequence number.
// Use from code holding the js lock (as everything in the port).
class OrderedTranscriptSink : public TranscriptFrameSink {
public:
    explicit OrderedTranscriptSink(OrderedTranscriptSinkOptions options);
    ~OrderedTranscriptSink() override;

    rt::Deferred<TranscriptPostResult> post(const std::string& kind, const Json& payload,
                                            const TranscriptPostOptions& options = {}) override;
    void flush() override;
    void close();

    struct State;

private:
    std::shared_ptr<State> s_;
};

}  // namespace lictor
