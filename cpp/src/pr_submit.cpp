// Domain: session-coordination
#include "lictor/pr_submit.hpp"

#include <regex>

#include "lictor/contracts/contract_runtime.hpp"

namespace lictor {

namespace {
constexpr int kDeadlineMs = 90'000;
constexpr const char* kPath = "/v1/prs/local/direct";
}  // namespace

Json request_direct_local_pr(const std::string& base_url, const std::string& session_id, const std::string& repo_path,
                             const std::optional<std::string>& branch, const http::Headers& auth_headers) {
    Json payload = Json::object({{"repo_path", repo_path}});
    if (branch) payload.set("branch", *branch);
    payload.set("session_id", session_id);
    http::Response res;
    try {
        res = http::post_json(base_url + kPath, payload, kDeadlineMs, auth_headers);  // Portus never follows redirects
    } catch (...) {
        throw PrSubmissionUnknownError();
    }
    if (res.status == 408 || res.status == 502 || res.status == 504) throw PrSubmissionUnknownError();
    if (res.status >= 300 && res.status < 400) throw PrSubmissionUnknownError();  // redirect: "error"
    if (!res.ok())
        throw std::runtime_error(std::string("Concordia POST ") + kPath + ": HTTP " + std::to_string(res.status) + " " +
                                 str::slice_units(res.body, 200));
    if (res.body.empty()) return Json::object();
    const auto v = js::parse(res.body);
    if (!v) throw PrSubmissionUnknownError();
    return *v;
}

namespace {
bool unknown_raw(int status, const std::string& body) {
    if (status == 408 || status == 502 || status == 504) return true;
    if (status != 200) return false;
    const auto r = js::parse(body);
    if (!r || !(r->is_object() || r->is_array())) return false;
    const Json* s = r->find("submitted");
    const Json* reason = r->find("reason");
    const Json* detail = r->find("detail");
    static const std::regex loss(R"(^Revisor /v1/local-prs(?:/[^/\s]+/retry)? (?:timed out after \d+ms$|request failed: ))");
    return s && s->is_bool() && !s->as_bool() && reason && reason->is_string() && reason->as_string() == "error" && detail &&
           detail->is_string() && std::regex_search(detail->as_string(), loss);
}
}  // namespace

bool is_unknown_pr_submission(int status, const std::string& body) {
    return contract::observe<bool>(
        {"C-12", "ec26bd6c", "src/pr-submit-outcome.ts:2"}, {}, [&] { return unknown_raw(status, body); },
        [&](const bool& result) -> contract::Verdict {
            if (status == 408 || status == 502 || status == 504)
                return result ? contract::Verdict{} : "a gateway or request timeout leaves the submission unknown";
            if (status != 200) return !result ? contract::Verdict{} : "a definitive HTTP rejection must pass through";
            const auto v = js::parse(body);
            if (!v) return !result ? contract::Verdict{} : "unrecognized response text must pass through";
            auto sf = [&](const char* k) -> std::optional<std::string> {
                const Json* x = v->find(k);
                return x && x->is_string() ? std::optional<std::string>(x->as_string()) : std::nullopt;
            };
            const Json* sub = v->find("submitted");
            const auto detail = sf("detail").value_or("");
            const bool loss = detail == "Revisor /v1/local-prs timed out after 15000ms" ||
                              detail == "Revisor /v1/local-prs request failed: fetch failed";
            if (sub && sub->is_bool() && !sub->as_bool() && sf("reason") == "error" && loss)
                return result ? contract::Verdict{} : "Concordia returned an unconfirmed Revisor POST outcome";
            if ((sub && sub->is_bool() && sub->as_bool()) || sf("reason") == "already_open" || sf("reason") == "no_commits" ||
                detail == "Revisor /v1/local-prs failed (409): conflict")
                return !result ? contract::Verdict{} : "a known acceptance or rejection must pass through";
            return {};
        });
}

std::string pr_submission_unknown_message(const std::string& repo, const std::string& branch) {
    return contract::observe<std::string>(
        {"C-13", "1100d899", "src/pr-submit-outcome.ts:7"}, {},
        [&] {
            const std::string target = !branch.empty() ? js::stringify(Json(branch)) : "(checkout branch could not be resolved)";
            return "PR submission result unknown for repository " + js::stringify(Json(repo)) + ", branch " + target + ". " +
                   "Do not resubmit. Check Concordia's read-only GET /v1/prs/revisor for the repository matching this checkout's origin and the branch in headRef.";
        },
        [&](const std::string& m) -> contract::Verdict {
            auto has = [&](const std::string& x) { return m.find(x) != std::string::npos; };
            return has(js::stringify(Json(repo))) && (branch.empty() || has(js::stringify(Json(branch)))) && has("result unknown") &&
                           has("Do not resubmit") && has("GET /v1/prs/revisor") && has("headRef")
                       ? contract::Verdict{}
                       : "the diagnostic must identify the target and the read-only reconciliation path";
        });
}

}  // namespace lictor
