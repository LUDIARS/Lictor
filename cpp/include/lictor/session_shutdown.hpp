// Domain: session-coordination
#pragma once
// src/session-shutdown.ts
#include <functional>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

struct ShutdownRequest {
    std::optional<std::string> reason;
    std::optional<bool> archive;
};

// Every async dependency is a blocking call (an `await`); a failure is an exception.
struct ShutdownDependencies {
    std::function<void()> on_start;                // optional
    std::function<void()> unregister;              // required
    std::function<bool()> is_cli_alive;            // optional
    std::function<void()> kill;                    // required
    std::function<void()> flush;                   // optional (bounded by flush_timeout_ms)
    std::function<std::optional<std::string>(const std::string& reason)> archive;  // required
    std::function<void()> report_session_end_done;  // optional
    std::function<void()> cleanup;                 // optional
    std::function<void()> schedule_exit;           // required
    std::function<void(const std::string&)> warn;  // optional
    std::optional<int> flush_timeout_ms;           // default 5000
};

struct ShutdownResult {
    bool already = false;                  // {ok:true, already:true}
    std::optional<std::string> archived;  // {ok:true, archived} (null when not archived)
    Json to_json() const;
};

using ShutdownResponder = std::function<void(const ShutdownResult&)>;

enum class ShutdownStep { unregister, stop, flush, archive, report };
enum class ShutdownProgress { started, done, failed };
// Told of every step, in order. A step with nothing to do is done at once.
using ShutdownWatch = std::function<void(ShutdownStep, ShutdownProgress)>;

class SessionShutdown {
public:
    explicit SessionShutdown(ShutdownDependencies deps) : deps_(std::move(deps)) {}
    // respond (optional) is called before cleanup so the HTTP reply goes out first.
    ShutdownResult run(const ShutdownRequest& request = {}, const ShutdownResponder& respond = {}, const ShutdownWatch& watch = {});

private:
    bool best_effort(const std::string& label, const std::function<void()>& operation);
    void warn(const std::string& label, const std::string& detail);
    ShutdownDependencies deps_;
    bool started_ = false;
};

// Validates the POST /v1/shutdown body; nullopt = invalid.
std::optional<ShutdownRequest> parse_shutdown_request(const Json& value);

}  // namespace lictor
