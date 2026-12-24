// Domain: native-runtime
#include "lictor/rt.hpp"

#include <atomic>
#include <unordered_map>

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

struct SerialQueue::State {
    std::mutex mu;
    std::deque<std::function<void()>> q;
    bool running = false;
};

SerialQueue::SerialQueue() : s_(std::make_shared<State>()) {}

void SerialQueue::push(std::function<void()> fn) {
    {
        std::lock_guard lock(s_->mu);
        s_->q.push_back(std::move(fn));
        if (s_->running) return;
        s_->running = true;
    }
    spawn([s = s_] {
        for (;;) {
            std::function<void()> next;
            {
                std::lock_guard lock(s->mu);
                if (s->q.empty()) {
                    s->running = false;
                    return;
                }
                next = std::move(s->q.front());
                s->q.pop_front();
            }
            try {
                next();
            } catch (...) {
                report_background_error("queued task");
            }
        }
    });
}

namespace {
// Portus timers may only be touched on the loop thread, so every call posts
// there. Our own id maps to the loop's id; `cancelled` makes clear_timer win
// even when the timer already fired and its task is waiting for the js lock
// (clearTimeout semantics).
struct TimerEntry {
    std::uint64_t loop_id = 0;
    std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
    bool repeat = false;
};
std::mutex g_timer_mu;
std::unordered_map<TimerId, TimerEntry> g_timers;
std::atomic<TimerId> g_next_timer{1};

TimerId add_timer(int ms, std::function<void()> fn, bool repeat) {
    const TimerId id = g_next_timer.fetch_add(1);
    TimerEntry entry;
    entry.repeat = repeat;
    auto cancelled = entry.cancelled;
    {
        std::lock_guard lock(g_timer_mu);
        g_timers.emplace(id, entry);
    }
    auto task = [id, repeat, cancelled, fn = std::move(fn)] {
        if (cancelled->load()) return;
        if (!repeat) {
            std::lock_guard lock(g_timer_mu);
            g_timers.erase(id);
        }
        spawn([cancelled, fn] {
            if (!cancelled->load()) fn();
        });
    };
    loop().post([id, ms, repeat, task = std::move(task)]() mutable {
        std::lock_guard lock(g_timer_mu);
        auto it = g_timers.find(id);
        if (it == g_timers.end() || it->second.cancelled->load()) return;
        it->second.loop_id = loop().set_timer(ms, std::move(task), repeat);
    });
    return id;
}
}  // namespace

TimerId set_timeout(int ms, std::function<void()> fn) { return add_timer(ms < 0 ? 0 : ms, std::move(fn), false); }

TimerId set_interval(int ms, std::function<void()> fn) { return add_timer(ms < 1 ? 1 : ms, std::move(fn), true); }

void clear_timer(TimerId id) {
    if (!id) return;
    std::uint64_t loop_id = 0;
    {
        std::lock_guard lock(g_timer_mu);
        auto it = g_timers.find(id);
        if (it == g_timers.end()) return;
        it->second.cancelled->store(true);
        loop_id = it->second.loop_id;
        g_timers.erase(it);
    }
    if (loop_id) loop().post([loop_id] { loop().cancel_timer(loop_id); });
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

std::optional<std::int64_t> parse_iso_ms(const std::string& s) {
    // YYYY-MM-DDTHH:MM:SS, digits only (no sscanf: MSVC rejects it as unsafe).
    if (s.size() < 19) return std::nullopt;
    const auto num = [&](std::size_t at, std::size_t len, int& out) {
        out = 0;
        for (std::size_t k = at; k < at + len; ++k) {
            if (s[k] < '0' || s[k] > '9') return false;
            out = out * 10 + (s[k] - '0');
        }
        return true;
    };
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
    if (!num(0, 4, y) || s[4] != '-' || !num(5, 2, mo) || s[7] != '-' || !num(8, 2, d) || s[10] != 'T' ||
        !num(11, 2, h) || s[13] != ':' || !num(14, 2, mi) || s[16] != ':' || !num(17, 2, sec))
        return std::nullopt;
    std::size_t i = 19;
    int ms = 0;
    if (i < s.size() && s[i] == '.') {
        ++i;
        int digits = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            if (digits < 3) ms = ms * 10 + (s[i] - '0');
            ++digits;
            ++i;
        }
        if (digits == 0) return std::nullopt;
        for (; digits < 3; ++digits) ms *= 10;
    }
    long offset_min = 0;
    if (i < s.size() && s[i] == 'Z') {
        ++i;
    } else if (i + 6 == s.size() && (s[i] == '+' || s[i] == '-') && s[i + 3] == ':') {
        const int oh = std::atoi(s.substr(i + 1, 2).c_str());
        const int om = std::atoi(s.substr(i + 4, 2).c_str());
        offset_min = (s[i] == '-' ? -1 : 1) * (oh * 60 + om);
        i += 6;
    } else {
        return std::nullopt;
    }
    if (i != s.size() || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 24 || mi > 59 || sec > 59) return std::nullopt;
    // days from civil (Howard Hinnant)
    const int yy = y - (mo <= 2);
    const int era = (yy >= 0 ? yy : yy - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(yy - era * 400);
    const unsigned doy = (153 * static_cast<unsigned>(mo + (mo > 2 ? -3 : 9)) + 2) / 5 + static_cast<unsigned>(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const std::int64_t days = static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
    return ((days * 24 + h) * 60 + mi - offset_min) * 60000 + static_cast<std::int64_t>(sec) * 1000 + ms;
}

std::string iso_now() { return iso_from_ms(now_ms()); }

void exit_process(int code) {
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}

}  // namespace lictor::rt
