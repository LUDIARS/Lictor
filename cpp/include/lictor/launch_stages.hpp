// Domain: session-coordination
#pragma once
// Tells the registry how far a launch has come (spec/interface/session-launch.md). Used only when a
// registry launched this session; every call is made under the js lock.
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/rt.hpp"
#include "lictor/turn_result.hpp"

namespace lictor {

inline constexpr const char* kLaunchUntilEnv = "LICTOR_LAUNCH_UNTIL";

struct LaunchStagesOptions {
    std::function<void(const Json& body)> send;  // blocks; throws when the report did not arrive
    bool has_prompt = false;
    bool until_result = false;
    // The first turn is over and reported: end the session. Only with until_result.
    std::function<void()> on_work_ended;
    std::function<void(const std::string&)> log;
    int settle_ms = 1'000;  // the CLI counts as started when it has lived this long
    int retry_ms = 1'000;
    int max_attempts = 3;
};

class LaunchStages : public std::enable_shared_from_this<LaunchStages> {
public:
    static std::shared_ptr<LaunchStages> create(LaunchStagesOptions options);

    void sidecar_open(int port);
    void cli_started(int pid);
    void screen_ready();
    void waiting_for_human();
    void prompt_retried() { ++attempts_; }
    void prompt_arrived();
    void prompt_refused();
    void transcript_line(const std::string& line);
    void cli_missing();
    void cli_exited(std::optional<int> exit_code);
    // The record of the session is kept at `path`, was not asked for (empty), or could not be kept (nullopt).
    void closed(const std::optional<std::string>& path);
    // Waits until everything said so far is sent or given up; false after timeout_ms.
    bool flush(int timeout_ms);

private:
    enum class Stage { Sidecar, Agent, Ready, Prompt, Work, Close, Done };

    explicit LaunchStages(LaunchStagesOptions options) : opts_(std::move(options)) {}
    Stage after(Stage stage) const;
    void pass(Stage stage, Json result);
    void fail(Stage stage, const std::string& reason, bool retryable = false, std::optional<int> exit_code = std::nullopt);
    void put(Json body);
    void drain();

    LaunchStagesOptions opts_;
    Stage at_ = Stage::Sidecar;  // the first stage not reported yet
    int attempts_ = 1;
    std::optional<int> pid_;
    TurnWatcher turn_;
    std::deque<Json> outbox_;
    std::optional<rt::Deferred<bool>> sending_;  // settled when the outbox is empty
};

}  // namespace lictor
