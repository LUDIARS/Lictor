// Domain: native-runtime
#pragma once
// JS-like execution model for the port.
//
// The TS code is single-threaded with interleaving only at `await`. The port
// keeps that: application code runs while holding one global lock (the "js
// lock"), and every blocking wait (network, child process, sleep, waiting on a
// Deferred) releases it for the duration. So a TS `async function` becomes an
// ordinary C++ function, `await x` becomes a blocking call, and a promise that
// is not awaited becomes rt::spawn. Shared state needs no extra locking as long
// as it is only touched by code holding the js lock, exactly as in Node.
//
// Entry points from other threads (HTTP handler workers, event-loop callbacks,
// timers, child-process readers) take the lock with rt::JsScope / rt::spawn.
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace portus {
class EventLoop;
}

namespace lictor::rt {

// Hold the js lock for this scope (no-op if this thread already holds it).
class JsScope {
public:
    JsScope();
    ~JsScope();
    JsScope(const JsScope&) = delete;
    JsScope& operator=(const JsScope&) = delete;

private:
    bool acquired_;
};

// Release the js lock for this scope (an `await`). No-op if not held.
class Await {
public:
    Await();
    ~Await();
    Await(const Await&) = delete;
    Await& operator=(const Await&) = delete;

private:
    bool released_;
};

bool holds_js_lock();

// The process-wide event loop (Portus) used for sockets, the sidecar and timers.
portus::EventLoop& loop();

// Run fn on a new thread under the js lock (a promise nobody awaits).
// Exceptions are reported to stderr and swallowed, like an unhandled
// rejection that the TS code guarded with .catch(() => {}).
void spawn(std::function<void()> fn);

// setTimeout / setInterval / clearTimeout. The callback runs under the js
// lock on its own thread, so it may block (await) without stalling the loop.
using TimerId = std::uint64_t;
TimerId set_timeout(int ms, std::function<void()> fn);
TimerId set_interval(int ms, std::function<void()> fn);
void clear_timer(TimerId id);

// await new Promise(r => setTimeout(r, ms))
void sleep_ms(int ms);

// Milliseconds since the epoch (Date.now()).
std::int64_t now_ms();
// new Date().toISOString()
std::string iso_now();
std::string iso_from_ms(std::int64_t ms);
// Date.parse for the ISO forms Lictor writes ("YYYY-MM-DDTHH:MM:SS[.sss]Z"
// and "+HH:MM" offsets). nullopt where Date.parse would give NaN.
std::optional<std::int64_t> parse_iso_ms(const std::string& s);

// A one-shot result that other code settles later (a Promise with external
// resolve). get() blocks, releasing the js lock while it waits.
// Thread-safety: thread-safe
template <class T>
class Deferred {
public:
    Deferred() : s_(std::make_shared<State>()) {}

    void resolve(T value) const {
        std::lock_guard lock(s_->mu);
        if (s_->done) return;
        s_->value = std::move(value);
        s_->done = true;
        s_->cv.notify_all();
    }
    void reject(std::exception_ptr e) const {
        std::lock_guard lock(s_->mu);
        if (s_->done) return;
        s_->error = std::move(e);
        s_->done = true;
        s_->cv.notify_all();
    }
    bool settled() const {
        std::lock_guard lock(s_->mu);
        return s_->done;
    }
    T get() const {
        Await a;
        std::unique_lock lock(s_->mu);
        s_->cv.wait(lock, [&] { return s_->done; });
        if (s_->error) std::rethrow_exception(s_->error);
        return *s_->value;
    }
    // nullopt on timeout.
    std::optional<T> get_for(int ms) const {
        Await a;
        std::unique_lock lock(s_->mu);
        if (!s_->cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return s_->done; })) return std::nullopt;
        if (s_->error) std::rethrow_exception(s_->error);
        return *s_->value;
    }

private:
    struct State {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        std::optional<T> value;
        std::exception_ptr error;
    };
    std::shared_ptr<State> s_;
};

// Run fn on another thread (under the js lock) and return a Deferred for its
// result: the equivalent of calling an async function without awaiting yet.
template <class F>
    requires std::invocable<F&>
auto async(F fn) -> Deferred<decltype(fn())> {
    using T = decltype(fn());
    Deferred<T> d;
    spawn([d, fn = std::move(fn)]() mutable {
        try {
            d.resolve(fn());
        } catch (...) {
            d.reject(std::current_exception());
        }
    });
    return d;
}

// Runs posted tasks one after another, in order, under the js lock (on a
// spawned thread). For event sources (socket messages, child output) whose
// handlers must see events in arrival order, as Node's event loop would.
class SerialQueue {
public:
    SerialQueue();
    void push(std::function<void()> fn);

private:
    struct State;
    std::shared_ptr<State> s_;
};

// Log an exception from a fire-and-forget task (stderr, best-effort).
void report_background_error(const char* where) noexcept;

// Process exit with the js lock held: flushes stdio. Never returns.
[[noreturn]] void exit_process(int code);

}  // namespace lictor::rt
