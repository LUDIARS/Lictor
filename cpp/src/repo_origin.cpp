// Domain: session-coordination
#include "lictor/repo_origin.hpp"

#include <regex>

#include "lictor/process.hpp"

namespace lictor {

namespace {
constexpr int kGitTimeoutMs = 5000;

std::string redact_http_origin_credentials(const std::string& origin) {
    static const std::regex re(R"(^(https?:\/\/)[^/?#]*@)", std::regex::ECMAScript | std::regex::icase);
    return std::regex_replace(origin, re, "$1", std::regex_constants::format_first_only);
}

std::optional<std::string> read_git_repo_origin(const std::string& cwd) {
    try {
        proc::RunOptions o;
        o.cwd = cwd;
        o.timeout_ms = kGitTimeoutMs;
        const auto r = proc::run("git", {"config", "--get", "remote.origin.url"}, o);
        if (r.status != 0) return std::nullopt;
        return r.out;
    } catch (...) {
        return std::nullopt;
    }
}
}  // namespace

std::optional<std::string> read_repo_origin(const std::string& cwd, const RepoOriginReader& read_origin) {
    try {
        const auto raw = read_origin ? read_origin(cwd) : read_git_repo_origin(cwd);
        if (!raw) return std::nullopt;
        const std::string origin = str::trim(*raw);
        if (origin.empty()) return std::nullopt;
        return redact_http_origin_credentials(origin);
    } catch (...) {
        return std::nullopt;
    }
}

Json with_repo_origin(Json payload) {
    const std::string repo = payload.at("repo_path").as_string();
    const auto origin = read_repo_origin(repo);
    payload.set("repo_origin", origin ? Json(*origin) : Json(nullptr));
    return payload;
}

}  // namespace lictor
