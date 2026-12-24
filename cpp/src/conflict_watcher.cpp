// Domain: context-injection
#include "lictor/conflict_watcher.hpp"

#include "lictor/numeric.hpp"

namespace lictor {

namespace {
constexpr const char* kSkillName = "lictor-conflicts";

std::string render_conflicts_body(const Json::Array& conflicts, const std::string& repo,
                                  const std::optional<std::string>& branch) {
    std::vector<std::string> lines;
    lines.push_back("**Conflict watch** — repo=`" + repo + "`" +
                    (branch && !branch->empty() ? ", branch=`" + *branch + "`" : ""));
    lines.push_back("");
    lines.push_back(std::to_string(conflicts.size()) + " other session(s) currently active here:");
    lines.push_back("");
    for (const auto& c : conflicts) {
        // String(c.id ?? c.session_id ?? "?")
        const Json* id = c.find("id");
        if (!id || id->is_null()) id = c.find("session_id");
        const std::string ids = id && !id->is_null() ? js::to_string(*id) : "?";
        auto field = [&](const char* k) -> std::optional<std::string> {
            const Json* v = c.find(k);
            if (v && js::truthy(*v)) return js::to_string(*v);
            return std::nullopt;
        };
        const auto host = field("host");
        const auto cwd = field("repo_path");
        const auto br = field("branch");
        lines.push_back("- `" + ids + "`" + (host ? " on " + *host : "") + (br ? ", branch `" + *br + "`" : "") +
                        (cwd ? " (" + *cwd + ")" : ""));
    }
    lines.push_back("");
    lines.push_back("_Coordinate before touching shared files / pushing the same branch._");
    return str::join(lines, "\n");
}
}  // namespace

Json ConflictState::to_json() const {
    return Json::object({{"count", count}, {"titleMark", json_opt_string(title_mark)}});
}

ConflictState refresh_conflict_state(ConcordiaClient& client, const std::string& session_id, SkillInjector& injector,
                                     const std::string& repo, const std::optional<std::string>& branch) {
    Json res;
    try {
        res = client.conflicts(repo, branch, session_id);
    } catch (...) {
        return {};
    }
    const Json::Array conflicts = res.at("conflicts").items();
    if (conflicts.empty()) {
        try {
            injector.write_skill(kSkillName, render_skill_md({kSkillName,
                                                              "Active conflicts on (repo, branch) — currently none",
                                                              "_No other sessions touching this repo / branch._"}));
        } catch (...) {
        }
        return {};
    }
    const std::string body = render_conflicts_body(conflicts, repo, branch);
    try {
        injector.write_skill(kSkillName,
                             render_skill_md({kSkillName,
                                              std::to_string(conflicts.size()) +
                                                  " other session(s) currently on the same repo/branch — proceed with care",
                                              body}));
    } catch (...) {
    }
    return {checked_narrow<int>(conflicts.size()), "⚠" + std::to_string(conflicts.size())};
}

}  // namespace lictor
