// Domain: native-runtime
#include "lictor/signals.hpp"

#include <windows.h>

#include <map>
#include <mutex>
#include <vector>

#include "lictor/rt.hpp"

namespace lictor::signals {

namespace {
std::mutex g_mu;
std::map<std::string, std::vector<std::function<void()>>> g_handlers;

void fire(const std::string& name) {
    std::vector<std::function<void()>> fns;
    {
        std::lock_guard lock(g_mu);
        fns = g_handlers[name];
    }
    for (auto& fn : fns) rt::spawn(fn);
}

BOOL WINAPI handler(DWORD type) {
    std::string name;
    switch (type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
            name = "SIGINT";
            break;
        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            name = "SIGHUP";
            break;
        default:
            return FALSE;
    }
    bool has = false;
    {
        std::lock_guard lock(g_mu);
        has = !g_handlers[name].empty() || (name == "SIGHUP" && !g_handlers["SIGTERM"].empty());
    }
    if (!has) return FALSE;
    fire(name);
    if (name == "SIGHUP") {
        fire("SIGTERM");
        // The console is going away; give the handlers a moment (Windows allows ~5 s).
        Sleep(4000);
    }
    return TRUE;
}
}  // namespace

void on(const std::string& name, std::function<void()> fn) {
    static std::once_flag once;
    std::call_once(once, [] { SetConsoleCtrlHandler(handler, TRUE); });
    std::lock_guard lock(g_mu);
    g_handlers[name].push_back(std::move(fn));
}

}  // namespace lictor::signals
