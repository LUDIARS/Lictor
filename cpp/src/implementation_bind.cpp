// Domain: session-coordination
#include "lictor/implementation_bind.hpp"

#include <set>

namespace lictor {

namespace {
constexpr int kDeadlineMs = 30'000;  // Concordia runs git (at most 20 s), then saves the binding
const std::set<std::string> kStages = {"session", "workspace", "repository", "project", "persistence"};
const std::set<std::string> kReasons = {
    "session_not_found", "session_inactive", "invalid_task",          "workspace_denied", "invalid_cwd",
    "git_unavailable",   "git_timeout",      "git_ownership",         "git_not_repository", "git_failed",
    "unnamed_branch",    "project_not_registered", "project_ambiguous", "identity_unavailable", "stale_session",
    "persistence_failed", "unexpected_failure"};
}  // namespace

ImplementationBindProxyError unknown_implementation_bind() {
    return ImplementationBindProxyError(
        502, Json::object({{"error", "implementation_bind_result_unknown"},
                           {"reason", "upstream_unavailable"},
                           {"stage", "transport"},
                           {"binding", "unknown"},
                           {"guidance", "Inspect the current Concordia session binding before retrying. The request may have committed."}}));
}

Json request_implementation_bind(const std::string& base_url, const std::string& session_id, const std::string& cwd,
                                 const std::string& task, const http::Headers& auth_headers) {
    try {
        const auto res = http::post_json(base_url + "/v1/implementation-tools/bind",
                                         Json::object({{"cwd", cwd}, {"task", task}, {"session_id", session_id}}),
                                         kDeadlineMs, auth_headers);
        const auto body = js::parse(res.body);
        if (!body || !body->is_object()) throw unknown_implementation_bind();
        if (res.ok()) return *body;
        const Json* err = body->find("error");
        if (res.status != 409 || !err || !err->is_string() || err->as_string() != "implementation_bind_failed")
            throw unknown_implementation_bind();
        const Json* reason = body->find("reason");
        const Json* stage = body->find("stage");
        const Json* binding = body->find("binding");
        throw ImplementationBindProxyError(
            409, Json::object({{"error", "implementation_bind_failed"},
                               {"reason", reason && reason->is_string() && kReasons.count(reason->as_string()) ? reason->as_string()
                                                                                                                : std::string("unexpected_failure")},
                               {"stage", stage && stage->is_string() && kStages.count(stage->as_string()) ? stage->as_string()
                                                                                                          : std::string("unknown")},
                               {"binding", binding && binding->is_string() && binding->as_string() == "unchanged" ? "unchanged" : "unknown"},
                               {"guidance", "Inspect the current Concordia session binding and the reported prerequisite before retrying the same checkout."}}));
    } catch (const ImplementationBindProxyError&) {
        throw;
    } catch (...) {
        throw unknown_implementation_bind();
    }
}

}  // namespace lictor
