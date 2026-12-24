// Domain: transcript-observation
#include "lictor/stat.hpp"

#include <initializer_list>

#include "lictor/concordia_types.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {
constexpr int kTimeoutMs = 5000;

std::optional<std::string> git(std::initializer_list<std::string> args, const std::string& cwd) {
    try {
        proc::RunOptions o;
        o.cwd = cwd;
        o.timeout_ms = kTimeoutMs;
        const auto r = proc::run("git", args, o);
        if (r.status != 0) return std::nullopt;
        return r.out;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::string> trim_or_null(const std::optional<std::string>& s) {
    if (!s) return std::nullopt;
    std::string t = str::trim(*s);
    if (t.empty()) return std::nullopt;
    return t;
}
}  // namespace

RepoStat gather_repo_stat(const std::string& cwd) {
    RepoStat st;
    st.branch = trim_or_null(git({"rev-parse", "--abbrev-ref", "HEAD"}, cwd));
    st.upstream = trim_or_null(git({"rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{u}"}, cwd));

    int staged = 0, unstaged = 0, untracked = 0;
    if (const auto status = git({"status", "--porcelain=v1"}, cwd)) {
        for (const auto& line : str::split(*status, "\n")) {
            if (line.empty()) continue;
            const char idx = line[0];
            const char wt = line.size() > 1 ? line[1] : ' ';
            if (idx == '?' && wt == '?') {
                ++untracked;
                continue;
            }
            if (idx != ' ' && idx != '?') ++staged;
            if (wt != ' ' && wt != '?') ++unstaged;
        }
    }

    int unpushed = 0;
    if (st.upstream) {
        const auto ahead = git({"rev-list", "--count", *st.upstream + "..HEAD"}, cwd);
        if (ahead) {
            const auto n = str::to_number(str::trim(*ahead));
            unpushed = n && *n == *n ? static_cast<int>(*n) : 0;
        }
    }

    const auto log = git({"log", "-1", "--format=%H%x09%cI%x09%s"}, cwd);
    if (log && !log->empty()) {
        auto parts = str::split(str::trim(*log), "\t");
        if (parts.size() >= 2 && !parts[0].empty() && !parts[1].empty()) {
            std::vector<std::string> rest(parts.begin() + 2, parts.end());
            st.last_commit = LastCommit{parts[0], parts[1], str::join(rest, "\t")};
        }
    }

    st.repo_path = cwd;
    st.dirty = staged + unstaged + untracked > 0;
    st.staged_count = staged;
    st.unstaged_count = unstaged;
    st.untracked_count = untracked;
    st.unpushed_count = unpushed;
    st.gathered_at = rt::iso_now();
    return st;
}

Json RepoStat::to_json() const {
    Json o = Json::object();
    o.set("repo_path", repo_path);
    o.set("branch", json_opt_string(branch));
    o.set("dirty", dirty);
    o.set("staged_count", staged_count);
    o.set("unstaged_count", unstaged_count);
    o.set("untracked_count", untracked_count);
    o.set("unpushed_count", unpushed_count);
    if (last_commit) {
        o.set("last_commit", Json::object({{"sha", last_commit->sha}, {"iso", last_commit->iso}, {"subject", last_commit->subject}}));
    } else {
        o.set("last_commit", nullptr);
    }
    o.set("upstream", json_opt_string(upstream));
    o.set("gathered_at", gathered_at);
    return o;
}

}  // namespace lictor
