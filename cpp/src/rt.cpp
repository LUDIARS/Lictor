#include "lictor/rt.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>

#include "portus/event_loop.hpp"

namespace lictor::rt {

namespace {
std::mutex g_js;
thread_local bool t_held = false;
}  // namespace

JsScope::JsScope() : acquired_(!t_held) {
    if (acquired_) {
        g_js.lock();
        t_held = true;
    }
}

JsScope::~JsScope() {
    if (acquired_) {
        t_held = false;
        g_js.unlock();
    }
}

Await::Await() : released_(t_held) {
    if (released_) {
        t_held = false;
        g_js.unlock();
    }
}

Await::~Await() {
    if (released_) {
        g_js.lock();
        t_held = true;
    }
}

bool holds_js_lock() { return t_held; }

portus::EventLoop& loop() {
    static portus::LoopThread* thread = new portus::LoopThread();  // lives until exit
    return thread->loop();
}

void report_background_error(const char* where) noexcept {
    try {
        throw;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lictor: %s: %s\n", where, e.what());
    } catch (...) {
        std::fprintf(stderr, "lictor: %s: unknown error\n", where);
    }
}

void spawn(std::function<void()> fn) {
    std::thread([fn = std::move(fn)] {
        JsScope js;
        try {
            fn();
        } catch (...) {
            report_background_error("background task");
        }
    }).detach();
}

TimerId set_timeout(int ms, std::function<void()> fn) {
    return loop().set_timer(ms < 0 ? 0 : ms, [fn = std::move(fn)] { spawn(fn); }, false);
}

TimerId set_interval(int ms, std::function<void()> fn) {
    return loop().set_timer(ms < 1 ? 1 : ms, [fn = std::move(fn)] { spawn(fn); }, true);
}

void clear_timer(TimerId id) {
    if (id) loop().cancel_timer(id);
}

void sleep_ms(int ms) {
    Await a;
    std::this_thread::sleep_for(std::chrono::milliseconds(ms < 0 ? 0 : ms));
}

std::int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string iso_from_ms(std::int64_t ms) {
    std::int64_t secs = ms / 1000;
    int milli = static_cast<int>(ms % 1000);
    if (milli < 0) {
        milli += 1000;
        --secs;
    }
    const std::time_t t = static_cast<std::time_t>(secs);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[96];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, milli);
    return buf;
}

std::string iso_now() { return iso_from_ms(now_ms()); }

void exit_process(int code) {
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}

}  // namespace lictor::rt
