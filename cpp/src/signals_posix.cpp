// Domain: native-runtime
#include "lictor/signals.hpp"

#include <csignal>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <vector>

#include "lictor/rt.hpp"

namespace lictor::signals {

namespace {
int g_pipe[2] = {-1, -1};
std::mutex g_mu;
std::map<int, std::vector<std::function<void()>>> g_handlers;

void on_signal(int sig) {
    const unsigned char b = static_cast<unsigned char>(sig);
    if (g_pipe[1] >= 0) {
        [[maybe_unused]] const auto n = ::write(g_pipe[1], &b, 1);
    }
}

void ensure_reader() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (::pipe(g_pipe) != 0) return;
        std::thread([] {
            for (;;) {
                unsigned char b = 0;
                const auto n = ::read(g_pipe[0], &b, 1);
                if (n <= 0) continue;
                std::vector<std::function<void()>> fns;
                {
                    std::lock_guard lock(g_mu);
                    fns = g_handlers[b];
                }
                for (auto& fn : fns) rt::spawn(fn);
            }
        }).detach();
    });
}

int number(const std::string& name) {
    if (name == "SIGINT") return SIGINT;
    if (name == "SIGTERM") return SIGTERM;
    if (name == "SIGHUP") return SIGHUP;
    return 0;
}
}  // namespace

void on(const std::string& name, std::function<void()> fn) {
    const int sig = number(name);
    if (!sig) return;
    ensure_reader();
    {
        std::lock_guard lock(g_mu);
        g_handlers[sig].push_back(std::move(fn));
    }
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(sig, &sa, nullptr);
}

}  // namespace lictor::signals
