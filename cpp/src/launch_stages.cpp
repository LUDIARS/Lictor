// Domain: session-coordination
#include "lictor/launch_stages.hpp"

#include <array>
#include <exception>
#include <utility>

#include "lictor/concordia.hpp"

// @implements spec/interface/session-launch.md
namespace lictor {

namespace {
// Indexed by LaunchStages::Stage.
constexpr std::array<const char*, 6> kNames{"sidecar", "agent", "ready", "prompt", "work", "close"};
}  // namespace

std::shared_ptr<LaunchStages> LaunchStages::create(LaunchStagesOptions options) {
    return std::shared_ptr<LaunchStages>(new LaunchStages(std::move(options)));
}

LaunchStages::Stage LaunchStages::after(Stage stage) const {
    if (stage == Stage::Ready && !opts_.has_prompt) return Stage::Done;
    if (stage == Stage::Prompt && !opts_.until_result) return Stage::Done;
    return stage == Stage::Done ? Stage::Done : static_cast<Stage>(static_cast<int>(stage) + 1);
}

void LaunchStages::put(Json body) {
    outbox_.push_back(std::move(body));
    if (sending_) return;
    sending_.emplace();
    rt::spawn([self = shared_from_this()] { self->drain(); });
}

// One at a time, in order. The registry drops a report of a stage that is over, so sending again is safe.
void LaunchStages::drain() {
    while (!outbox_.empty()) {
        const Json body = outbox_.front();
        for (int attempt = 1;; ++attempt) {
            try {
                opts_.send(body);
                break;
            } catch (const ConcordiaError& e) {
                if (e.kind != ConcordiaError::Kind::rejected && attempt < opts_.max_attempts) {
                    rt::sleep_ms(opts_.retry_ms);
                    continue;
                }
                if (opts_.log) opts_.log(std::string("launch stage not reported: ") + e.what());
            } catch (const std::exception& e) {
                if (opts_.log) opts_.log(std::string("launch stage not reported: ") + e.what());
            }
            break;
        }
        outbox_.pop_front();
    }
    const auto done = *sending_;
    sending_.reset();
    done.resolve(true);
}

bool LaunchStages::flush(int timeout_ms) {
    if (!sending_) return true;
    const auto sending = *sending_;
    return sending.get_for(timeout_ms).has_value();
}

void LaunchStages::pass(Stage stage, Json result) {
    if (stage < at_ || at_ == Stage::Done) return;
    at_ = after(stage);
    put(Json::object({{"stage", kNames.at(static_cast<std::size_t>(stage))}, {"status", "succeeded"}, {"result", std::move(result)}}));
}

void LaunchStages::fail(Stage stage, const std::string& reason, bool retryable, std::optional<int> exit_code) {
    if (stage < at_ || at_ == Stage::Done) return;
    at_ = Stage::Done;
    Json body = Json::object({{"stage", kNames.at(static_cast<std::size_t>(stage))}, {"status", "failed"}, {"reason", reason}, {"retryable", retryable}});
    if (exit_code) body.set("exitCode", *exit_code);
    put(std::move(body));
}

void LaunchStages::sidecar_open(int port) { pass(Stage::Sidecar, Json::object({{"port", port}})); }

void LaunchStages::cli_started(int pid) {
    pid_ = pid;
    rt::set_timeout(opts_.settle_ms, [self = shared_from_this(), pid] { self->pass(Stage::Agent, Json::object({{"pid", pid}})); });
}

void LaunchStages::screen_ready() {
    if (pid_) pass(Stage::Agent, Json::object({{"pid", *pid_}}));
    pass(Stage::Ready, Json::object({{"screen", "input"}}));
}

void LaunchStages::waiting_for_human() { fail(Stage::Ready, "needs-human"); }

// The first message in the transcript is the prompt, so the screen took input whatever the gate saw.
void LaunchStages::prompt_arrived() {
    if (!opts_.has_prompt || at_ > Stage::Prompt) return;
    screen_ready();
    pass(Stage::Prompt, Json::object({{"accepted", true}, {"attempts", attempts_}}));
}

void LaunchStages::prompt_refused() {
    if (opts_.has_prompt) fail(Stage::Prompt, "prompt-not-accepted");
}

void LaunchStages::transcript_line(const std::string& line) {
    if (at_ != Stage::Work) return;
    const auto turn = turn_.consume(line);
    if (!turn) return;
    if (turn->succeeded) {
        const Json usage = Json::object({{"input", turn->input_tokens}, {"output", turn->output_tokens}});
        pass(Stage::Work, Json::object({{"outcome", "completed"}, {"summary", turn->summary}, {"usage", usage}}));
    } else {
        fail(Stage::Work, "turn-failed");
    }
    if (opts_.on_work_ended) opts_.on_work_ended();
}

void LaunchStages::cli_missing() { fail(Stage::Agent, "cli-not-found"); }

void LaunchStages::cli_exited(std::optional<int> exit_code) { fail(at_, "cli-exited", false, exit_code); }

void LaunchStages::closed(const std::optional<std::string>& path) {
    if (!opts_.until_result) return;
    if (path) pass(Stage::Close, Json::object({{"archived", *path}}));
    else fail(Stage::Close, "archive-failed");
}

}  // namespace lictor
