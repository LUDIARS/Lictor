// Domain: transcript-observation
#include "lictor/user_activity.hpp"

#include <limits>
#include <memory>

#include "lictor/rt.hpp"

namespace lictor {

std::function<void()> create_user_activity_signal(UserActivitySignalDeps deps) {
    auto now = deps.now ? deps.now : [] { return rt::now_ms(); };
    auto last = std::make_shared<std::int64_t>(std::numeric_limits<std::int64_t>::min());
    return [deps, now, last] {
        const auto t = now();
        if (deps.debounce_ms > 0 && *last != std::numeric_limits<std::int64_t>::min() && t - *last < deps.debounce_ms) return;
        *last = t;
        deps.send();
    };
}

}  // namespace lictor
