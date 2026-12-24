// Domain: session-coordination
#include "lictor/exit_deadline.hpp"

#include <atomic>
#include <memory>

#include "lictor/rt.hpp"

namespace lictor {

void exit_after_cleanup(ExitDeadlineOptions options) {
    auto exited = std::make_shared<std::atomic<bool>>(false);
    auto opts = std::make_shared<ExitDeadlineOptions>(std::move(options));
    auto finish = [exited, opts] {
        if (exited->exchange(true)) return;
        opts->exit();
    };
    rt::set_timeout(opts->deadline_ms, [exited, opts, finish] {
        if (*exited) return;
        if (opts->warn) opts->warn("cleanup did not settle within " + std::to_string(opts->deadline_ms) + "ms — exiting anyway");
        finish();
    });
    rt::spawn([opts, finish] {
        try {
            opts->cleanup();
        } catch (const std::exception& e) {
            if (opts->warn) opts->warn(std::string("cleanup failed: ") + e.what());
        } catch (...) {
            if (opts->warn) opts->warn("cleanup failed: unknown error");
        }
        finish();
    });
}

}  // namespace lictor
