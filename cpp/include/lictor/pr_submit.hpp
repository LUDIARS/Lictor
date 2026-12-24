// Domain: session-coordination
#pragma once
// src/pr-submit-proxy.ts + src/pr-submit-outcome.ts (LI-PR-SUBMIT-01)
#include <optional>
#include <stdexcept>
#include <string>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

class PrSubmissionUnknownError : public std::runtime_error {
public:
    PrSubmissionUnknownError() : std::runtime_error("pr_submission_result_unknown") {}
};
Json request_direct_local_pr(const std::string& base_url, const std::string& session_id, const std::string& repo_path,
                             const std::optional<std::string>& branch, const http::Headers& auth_headers = {});
bool is_unknown_pr_submission(int status, const std::string& body);
std::string pr_submission_unknown_message(const std::string& repo, const std::string& branch);

}  // namespace lictor
