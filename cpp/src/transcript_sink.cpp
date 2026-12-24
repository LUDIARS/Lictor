// Domain: transcript-observation
// src/transcript-sink.ts
#include "lictor/transcript_sink.hpp"

#include <cmath>
#include <deque>
#include <utility>

namespace lictor {

namespace {

constexpr int kDefaultTimeoutMs = 2'000;
constexpr int kDefaultMaxAttempts = 3;
constexpr int kDefaultRetryBaseMs = 100;
constexpr int kDefaultMaxQueue = 1'000;

int positive_int(const std::optional<int>& value, int fallback) { return value && *value > 0 ? *value : fallback; }

// asError(): non-Error throws become Error(String(error)).
std::exception_ptr as_error(std::exception_ptr e) {
    try {
        std::rethrow_exception(e);
    } catch (const std::exception&) {
        return e;
    } catch (...) {
        return std::make_exception_ptr(std::runtime_error("unknown error"));
    }
}

std::optional<std::string> sink_error_code(const std::exception_ptr& e) {
    try {
        std::rethrow_exception(e);
    } catch (const TranscriptSinkError& err) {
        return err.code();
    } catch (...) {
        return std::nullopt;
    }
}

bool is_retryable(const std::exception_ptr& e) { return sink_error_code(e) == "transcript_http_error"; }

// timeout / network failure / HTTP 4xx-5xx: the request may have reached the
// server and been persisted (see deliverWithRetry).
bool is_uncertain_delivery(const std::exception_ptr& e) { return sink_error_code(e) == "transcript_http_error"; }

struct QueuedFrame {
    std::int64_t seq;
    std::string kind;
    Json payload;
    bool require_persisted;
};

}  // namespace

struct OrderedTranscriptSink::State {
    OrderedTranscriptSinkOptions options;
    std::int64_t next_seq = 0;
    int pending_count = 0;
    bool closed = false;
    std::exception_ptr failure;

    int timeout_ms = kDefaultTimeoutMs;
    int max_attempts = kDefaultMaxAttempts;
    int retry_base_ms = kDefaultRetryBaseMs;
    int max_queue = kDefaultMaxQueue;

    struct Job {
        QueuedFrame frame;
        rt::Deferred<TranscriptPostResult> delivery;
        rt::Deferred<bool> chain;  // settles (never rejects) after the delivery settled
    };
    std::deque<Job> queue;
    bool draining = false;
    // `this.chain`: the chain link of the most recently posted frame.
    std::optional<rt::Deferred<bool>> last_chain;

    TranscriptPostResult deliver(const QueuedFrame& frame) const {
        const std::string url = options.base_url + "/v1/sessions/" + str::encode_uri_component(options.session_id) +
                                "/transcript-frame";
        http::Request req;
        req.method = "POST";
        req.json_body = true;
        req.body = js::stringify(Json::object({{"seq", frame.seq}, {"kind", frame.kind}, {"payload", frame.payload}}));
        if (options.get_headers) req.headers = options.get_headers();
        req.timeout_ms = timeout_ms;
        http::Response response;
        try {
            response = options.fetch_fn ? options.fetch_fn(url, req) : http::request(url, req);
        } catch (...) {
            throw TranscriptSinkError("transcript_http_error",
                                      "transcript POST failed for seq=" + std::to_string(frame.seq),
                                      as_error(std::current_exception()));
        }
        if (!response.ok()) {
            throw TranscriptSinkError("transcript_http_error", "transcript POST returned HTTP " +
                                                                   std::to_string(response.status) +
                                                                   " for seq=" + std::to_string(frame.seq));
        }
        Json raw;
        try {
            raw = Json::parse(response.body, 512);
        } catch (...) {
            throw TranscriptSinkError("transcript_protocol_error",
                                      "transcript POST returned invalid JSON for seq=" + std::to_string(frame.seq),
                                      as_error(std::current_exception()));
        }
        // z.object({ persisted: z.boolean() }).passthrough()
        const Json* persisted = raw.is_object() ? raw.find("persisted") : nullptr;
        if (!persisted || !persisted->is_bool()) {
            throw TranscriptSinkError("transcript_protocol_error",
                                      "transcript POST response omitted persisted for seq=" + std::to_string(frame.seq));
        }
        return {frame.seq, persisted->as_bool()};
    }

    TranscriptPostResult deliver_with_retry(const QueuedFrame& frame) const {
        std::exception_ptr last_error;
        // An attempt that ended in a timeout / network failure may have been
        // persisted. When a later attempt answers persisted:false (the server
        // treated the same seq as a duplicate), that uncertain send succeeded:
        // at-least-once is the normal case, so requirePersisted counts it.
        int uncertain_attempts = 0;
        for (int attempt = 1; attempt <= max_attempts; ++attempt) {
            TranscriptPostResult result;
            try {
                result = deliver(frame);
            } catch (...) {
                last_error = as_error(std::current_exception());
                if (is_uncertain_delivery(last_error)) ++uncertain_attempts;
                if (!is_retryable(last_error) || attempt == max_attempts) break;
                const int wait = retry_base_ms * static_cast<int>(std::pow(2, attempt - 1));
                if (options.sleep) options.sleep(wait);
                else rt::sleep_ms(wait);
                continue;
            }
            if (frame.require_persisted && !result.persisted) {
                if (uncertain_attempts > 0) return {frame.seq, true};
                // No uncertain send and persisted:false: the seq really collided
                // with another writer. Passing it would bind a different frame.
                last_error = std::make_exception_ptr(TranscriptSinkError(
                    "transcript_not_persisted",
                    "transcript seq=" + std::to_string(frame.seq) + " was not newly persisted"));
                break;
            }
            return result;
        }
        throw TranscriptSinkError("transcript_sink_failed",
                                  "failed to persist transcript seq=" + std::to_string(frame.seq) + " after " +
                                      std::to_string(max_attempts) + " attempts",
                                  last_error);
    }

    // Runs the queued deliveries one after another (the promise chain).
    static void drain(const std::shared_ptr<State>& s) {
        while (!s->queue.empty()) {
            Job job = std::move(s->queue.front());
            s->queue.pop_front();
            try {
                if (s->failure) std::rethrow_exception(s->failure);
                TranscriptPostResult result = s->deliver_with_retry(job.frame);
                s->pending_count--;
                job.delivery.resolve(result);
            } catch (...) {
                std::exception_ptr err = as_error(std::current_exception());
                s->failure = err;
                s->pending_count--;
                job.delivery.reject(err);
            }
            job.chain.resolve(true);
        }
        s->draining = false;
    }
};

OrderedTranscriptSink::OrderedTranscriptSink(OrderedTranscriptSinkOptions options) : s_(std::make_shared<State>()) {
    s_->next_seq = options.initial_seq.value_or(0);
    s_->timeout_ms = positive_int(options.timeout_ms, kDefaultTimeoutMs);
    s_->max_attempts = positive_int(options.max_attempts, kDefaultMaxAttempts);
    s_->retry_base_ms = positive_int(options.retry_base_ms, kDefaultRetryBaseMs);
    s_->max_queue = positive_int(options.max_queue, kDefaultMaxQueue);
    s_->options = std::move(options);
}

OrderedTranscriptSink::~OrderedTranscriptSink() = default;

rt::Deferred<TranscriptPostResult> OrderedTranscriptSink::post(const std::string& kind, const Json& payload,
                                                               const TranscriptPostOptions& options) {
    rt::JsScope js;
    rt::Deferred<TranscriptPostResult> delivery;
    if (s_->closed) {
        delivery.reject(std::make_exception_ptr(
            TranscriptSinkError("transcript_sink_closed", "transcript sink is closed")));
        return delivery;
    }
    if (s_->failure) {
        delivery.reject(std::make_exception_ptr(TranscriptSinkError(
            "transcript_sink_failed", "transcript sink is unavailable after a permanent delivery failure",
            s_->failure)));
        return delivery;
    }
    if (s_->pending_count >= s_->max_queue) {
        delivery.reject(std::make_exception_ptr(TranscriptSinkError(
            "transcript_sink_overflow", "transcript queue limit exceeded (" + std::to_string(s_->max_queue) + ")")));
        return delivery;
    }

    QueuedFrame frame{s_->next_seq++, kind, payload, options.require_persisted};
    s_->pending_count++;
    State::Job job{std::move(frame), delivery, rt::Deferred<bool>{}};
    s_->last_chain = job.chain;
    s_->queue.push_back(std::move(job));
    if (!s_->draining) {
        s_->draining = true;
        auto s = s_;
        rt::spawn([s] { State::drain(s); });
    }
    return delivery;
}

void OrderedTranscriptSink::flush() {
    rt::JsScope js;
    if (s_->last_chain) s_->last_chain->get();
    if (s_->failure) std::rethrow_exception(s_->failure);
}

void OrderedTranscriptSink::close() {
    rt::JsScope js;
    s_->closed = true;
    flush();
}

}  // namespace lictor
