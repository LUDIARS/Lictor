// Domain: session-coordination
#include "lictor/work_chains.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "lictor/implementation_bind.hpp"
#include "lictor/pr_submit.hpp"

// @implements spec/interface/sidecar-work.md
namespace lictor {

namespace {
using Effect = portus::UnitEffect;

constexpr int kReplyFlushMs = 200;  // lets the last answer out before the process goes

const Json* member(const Json& value, const char* key) { return value.is_object() ? value.find(key) : nullptr; }

std::string text(const Json& value, const char* key) {
    const Json* v = member(value, key);
    return v && v->is_string() ? v->as_string() : std::string();
}

// "project_not_registered" as the name of a step's error.
std::string kind_of(std::string word) {
    std::ranges::replace(word, '_', '-');
    return portus::chain_name_valid(word) ? word : std::string("unexpected-failure");
}

// The outcome of handing a branch over for review: both ways answer alike.
void report_submission(ChainRun& run, const std::string& first, const std::string& submit, const Json& reply, Json found) {
    const Json* pr = member(reply, "pullRequest");
    const bool again = member(reply, "resubmitted") && *member(reply, "resubmitted") == Json(true);
    const bool fresh = member(reply, "submitted") && *member(reply, "submitted") == Json(true);
    run.done(first, std::move(found), Effect::none);
    if (!fresh && !again) {
        const std::string reason = text(reply, "reason");
        const bool unknown = is_unknown_pr_submission(200, js::stringify(reply));
        const Json why = Json::object({{"reason", reason}});
        run.fail(submit, unknown ? "submit-unknown" : "submit-refused", false, unknown ? Effect::unknown : Effect::none, why);
        run.finish(Json::object());
        return;
    }
    Json data = Json::object({{"prId", pr ? text(*pr, "id") : std::string()}, {"state", again ? "resubmitted" : "submitted"}, {"retried", again}});
    run.done(submit, data);
    run.finish(std::move(data));
}

void report_unsubmitted(ChainRun& run, const std::string& first, const std::string& submit, const ConcordiaError& e) {
    if (e.kind == ConcordiaError::Kind::unavailable) {
        run.fail(first, "concordia-unavailable", true, Effect::none);
    } else {
        const bool refused = e.kind == ConcordiaError::Kind::rejected;
        const Json why = Json::object({{"reason", e.word}});
        run.done(first, std::nullopt, Effect::none);
        run.fail(submit, refused ? "submit-refused" : "submit-unknown", false, refused ? Effect::none : Effect::unknown, why);
    }
    run.finish(Json::object());
}
}  // namespace

ChainWork binding_write_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id, std::string cwd, std::string task) {
    return {.number = 1, .name = "binding-write", .timeout_ms = 30'000, .steps = 2, .run = [=](ChainRun& run) {
        const auto inspect = run.add("inspect");
        const auto save = run.add("save", inspect);
        run.start(inspect);
        try {
            const Json reply = concordia->bind_implementation(session_id, cwd, task);
            const Json found = Json::object({{"branch", text(reply, "branch")}});
            const Json project = Json::object({{"projectCode", text(reply, "project_code")}});
            run.done(inspect, found, Effect::none);
            run.done(save, project);
            run.finish(Json::object({{"branch", text(reply, "branch")}, {"projectCode", text(reply, "project_code")}}));
        } catch (const ImplementationBindProxyError& e) {
            const std::string stage = text(e.body, "stage");
            const std::string reason = text(e.body, "reason");
            const bool untouched = text(e.body, "binding") == "unchanged";
            const bool retryable = untouched && (reason == "git_timeout" || reason == "persistence_failed");
            // Without an answer nobody knows how far it came; the write is what may have happened.
            const bool saving = stage == "project" || stage == "persistence" || stage == "transport";
            if (saving) run.done(inspect, std::nullopt, Effect::none);
            run.fail(saving ? save : inspect, kind_of(reason), retryable, untouched ? Effect::none : Effect::unknown);
            run.finish(Json::object());
        }
    }};
}

ChainWork service_operate_chain(std::shared_ptr<ConcordiaClient> concordia, std::string excubitor_url, ServiceOperation operation, ServiceOperationTimes times) {
    return {.number = 2, .name = "service-operate", .timeout_ms = 2'100'000, .steps = 4, .depth = 3, .run = [=](ChainRun& run) {
        const auto session = run.add("session", "", false);
        const auto release = run.add("release", session, false);
        run.start(session);
        const auto claim = run.add("claim", "", true, session);
        const auto operate = run.add("operate", claim, true, session);
        run.start(claim);
        ServiceOperationWatch watch;
        watch.claimed = [&](bool recorded) {
            run.done(claim, Json::object({{"recorded", recorded}}));
            run.start(operate);
        };
        watch.releasing = [&](const Json& so_far) {
            const std::string reason = text(so_far, "reason");
            if (reason.starts_with("testing_claim")) {
                const Json* others = member(so_far, "conflicts");
                Json conflicts = Json::array();
                if (others && others->is_array())
                    for (const auto& other : others->items()) conflicts.push_back(Json::object({{"session", text(other, "session_id")}, {"service", text(other, "service")}}));
                run.fail(claim, kind_of(reason), reason == "testing_claim_unavailable",
                         reason == "testing_claim_conflict" ? Effect::none : Effect::unknown, Json::object({{"conflicts", std::move(conflicts)}}));
            } else if (reason.empty()) {
                run.done(operate);
            } else {
                const bool untouched = reason == "service_not_found" || reason == "excubitor_unreachable";
                run.fail(operate, kind_of(reason), reason == "excubitor_unreachable", untouched ? Effect::none : Effect::unknown);
            }
            run.done(session, Json::object({{"outcome", reason.empty() ? "operated" : reason}}));
            run.start(release);
        };
        const Json out = operate_service(*concordia, excubitor_url, operation, times, watch);
        const std::string claimed = text(out, "claim");
        if (claimed == "release_failed") run.fail(release, "release-failed", true, Effect::unknown);
        else run.done(release, Json::object({{"released", claimed == "released"}}));
        Json data = Json::object({{"claim", claimed}});
        if (*member(out, "ok") == Json(true)) run.finish(std::move(data));
        else run.finish_failed("operate-failed", std::move(data));
    }};
}

ChainWork review_submit_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id) {
    return {.number = 3, .name = "review-submit", .timeout_ms = 120'000, .steps = 2, .run = [=](ChainRun& run) {
        const auto resolve = run.add("resolve");
        const auto submit = run.add("submit", resolve);
        run.start(resolve);
        try {
            report_submission(run, resolve, submit, concordia->submit_implementation_review(session_id), Json::object());
        } catch (const ConcordiaError& e) {
            report_unsubmitted(run, resolve, submit, e);
        }
    }};
}

ChainWork pr_submit_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id, std::string repo_path, std::optional<std::string> branch) {
    return {.number = 4, .name = "pr-submit", .timeout_ms = 120'000, .steps = 2, .run = [=](ChainRun& run) {
        const auto checkout = run.add("checkout");
        const auto submit = run.add("submit", checkout);
        run.start(checkout);
        try {
            report_submission(run, checkout, submit, concordia->submit_direct_local_pr(session_id, repo_path, branch),
                              branch ? Json::object({{"branch", *branch}}) : Json::object());
        } catch (const PrSubmissionUnknownError&) {
            run.done(checkout, std::nullopt, Effect::none);
            run.fail(submit, "submit-unknown", false, Effect::unknown);
            run.finish(Json::object());
        } catch (const ConcordiaError& e) {
            report_unsubmitted(run, checkout, submit, e);
        }
    }};
}

ChainWork worktree_operate_chain(std::string op, std::function<structor::StructorOutcome()> operate) {
    return {.number = 5, .name = "worktree-operate", .timeout_ms = 185'000, .steps = 1, .run = [=](ChainRun& run) {
        const auto apply = run.add("apply");
        run.start(apply);
        const auto outcome = operate();
        const Json empty = Json::object();
        const Json& result = outcome.result ? *outcome.result : empty;
        Json data = Json::object({{"op", op}, {"path", text(result, "path")}, {"branch", text(result, "branch")}});
        if (outcome.status == "done") {
            run.done(apply, data);
            run.finish(std::move(data));
            return;
        }
        const std::string code = outcome.error ? outcome.error->first : std::string();
        const Json why = Json::object({{"code", code}, {"message", outcome.error ? outcome.error->second : std::string()}});
        const bool untouched = outcome.status != "error";
        const std::string kind = outcome.status == "refused"           ? "refused"
                                 : outcome.status == "usage"           ? "invalid-request"
                                 : outcome.status == "unavailable"     ? "structor-unavailable"
                                 : code == "structor_outcome_unknown" ? "structor-outcome-unknown"
                                                                       : "structor-failed";
        run.fail(apply, kind, false, untouched ? Effect::none : Effect::unknown, why);
        run.finish(Json::object({{"op", op}}));
    }};
}

ChainWork session_shutdown_chain(std::shared_ptr<SessionShutdown> shutdown, ShutdownRequest request) {
    return {.number = 6, .name = "session-shutdown", .timeout_ms = 60'000, .steps = 0, .depth = 1, .run = [=](ChainRun& run) {
        struct Step {
            ShutdownStep step;
            const char* name;
            const char* failure;
            bool retryable;
            std::string id;
        };
        std::array steps{Step{ShutdownStep::unregister, "unregister", "registry-unavailable", false, {}},
                         Step{ShutdownStep::stop, "stop", "stop-failed", true, {}},
                         Step{ShutdownStep::flush, "flush", "flush-timeout", false, {}},
                         Step{ShutdownStep::archive, "archive", "archive-failed", false, {}},
                         Step{ShutdownStep::report, "report", "registry-unavailable", false, {}}};
        const auto watch = [&](ShutdownStep step, ShutdownProgress progress) {
            if (steps.front().id.empty()) {
                std::string after;
                for (auto& s : steps) after = s.id = run.add(s.name, after, false);
            }
            const auto& at = *std::ranges::find(steps, step, &Step::step);
            if (progress == ShutdownProgress::started) run.start(at.id);
            else if (progress == ShutdownProgress::done) run.done(at.id);
            else run.fail(at.id, at.failure, at.retryable, Effect::unknown);
        };
        (void)shutdown->run(
            request,
            [&](const ShutdownResult& result) {
                Json data = Json::object({{"archived", json_opt_string(result.archived)}});
                if (result.already) data.set("already", true);
                run.finish(std::move(data));
                rt::sleep_ms(kReplyFlushMs);
            },
            watch);
    }};
}

}  // namespace lictor
