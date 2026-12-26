// Domain: session-coordination
// src/session-shutdown.ts
#include "lictor/session_shutdown.hpp"

#include <exception>
#include <stdexcept>

#include "lictor/rt.hpp"

// @implements spec/feature/session-shutdown.md

namespace lictor {

namespace {

constexpr int kDefaultFlushTimeoutMs = 5'000;

std::string error_detail(std::exception_ptr error) {
    try {
        std::rethrow_exception(error);
    } catch (const std::exception& e) {
        return e.what();
    } catch (...) {
        return "unknown error";
    }
}

std::string normalize_reason(const std::optional<std::string>& value) {
    const std::string reason = value ? str::trim(*value) : "";
    return !reason.empty() ? str::slice_units(reason, 200) : "session-end";
}

// Promise.race([operation, timeout]): the operation keeps running in the
// background when the timeout wins.
void with_timeout(const std::function<void()>& operation, int timeout_ms) {
    auto done = rt::async([operation] {
        operation();
        return true;
    });
    if (!done.get_for(timeout_ms)) {
        throw std::runtime_error("timed out after " + std::to_string(timeout_ms) + "ms");
    }
}

}  // namespace

Json ShutdownResult::to_json() const {
    if (already) return Json::object({{"ok", true}, {"already", true}});
    return Json::object({{"ok", true}, {"archived", archived ? Json(*archived) : Json()}});
}

ShutdownResult SessionShutdown::run(const ShutdownRequest& request, const ShutdownResponder& respond, const ShutdownWatch& watch) {
    if (started_) {
        ShutdownResult repeated;
        repeated.already = true;
        if (respond) respond(repeated);
        return repeated;
    }
    started_ = true;
    if (deps_.on_start) deps_.on_start();

    const auto step = [&](ShutdownStep which, const std::string& label, const std::function<void()>& operation) {
        if (watch) watch(which, ShutdownProgress::started);
        const bool ok = !operation || best_effort(label, operation);
        if (watch) watch(which, ok ? ShutdownProgress::done : ShutdownProgress::failed);
    };
    step(ShutdownStep::unregister, "Concordia unregister", deps_.unregister);
    const bool alive = !deps_.is_cli_alive || deps_.is_cli_alive();
    step(ShutdownStep::stop, "wrapped process termination", alive ? deps_.kill : std::function<void()>());
    std::function<void()> flush;
    if (deps_.flush) {
        flush = [operation = deps_.flush, timeout_ms = deps_.flush_timeout_ms.value_or(kDefaultFlushTimeoutMs)] {
            with_timeout(operation, timeout_ms);
        };
    }
    step(ShutdownStep::flush, "transcript flush", flush);
    std::optional<std::string> archived;
    std::function<void()> archive;
    if (request.archive != false) archive = [&] { archived = deps_.archive(normalize_reason(request.reason)); };
    step(ShutdownStep::archive, "session archive", archive);

    // 完了通知は「PID を止めてよい」の合図なので、kill / flush / archive の後に出す。
    step(ShutdownStep::report, "session-end completion report", deps_.report_session_end_done);

    ShutdownResult result;
    result.archived = archived;
    // sidecar route は response の finish/close を待つ responder を渡す。応答後なら
    // cleanup が HTTP listener を閉じても response を途中で切らない。
    if (respond) respond(result);
    if (deps_.cleanup) best_effort("session resource cleanup", deps_.cleanup);
    try {
        deps_.schedule_exit();
    } catch (...) {
        warn("sidecar exit scheduling", error_detail(std::current_exception()));
    }
    return result;
}

bool SessionShutdown::best_effort(const std::string& label, const std::function<void()>& operation) {
    try {
        operation();
        return true;
    } catch (...) {
        warn(label, error_detail(std::current_exception()));
        return false;
    }
}

void SessionShutdown::warn(const std::string& label, const std::string& detail) {
    if (deps_.warn) deps_.warn(label + " failed: " + detail);
}

std::optional<ShutdownRequest> parse_shutdown_request(const Json& value) {
    if (!value.is_object()) return std::nullopt;
    const Json* reason = value.find("reason");
    const Json* archive = value.find("archive");
    if (reason && !reason->is_string()) return std::nullopt;
    if (archive && !archive->is_bool()) return std::nullopt;
    ShutdownRequest request;
    if (reason) request.reason = reason->as_string();
    if (archive) request.archive = archive->as_bool();
    return request;
}

}  // namespace lictor
