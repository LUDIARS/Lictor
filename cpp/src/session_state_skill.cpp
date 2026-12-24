// Domain: session-coordination
// src/session-state-skill.ts
#include "lictor/session_state_skill.hpp"

#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

void write_session_state_skill(SkillInjector& injector, const std::optional<RepoStat>& stat) {
    if (!stat) return;
    std::vector<std::string> lines;
    lines.push_back("Snapshot at " + stat->gathered_at + " (refreshed every 10 min by Lictor).");
    lines.push_back("");
    lines.push_back("- branch: `" + stat->branch.value_or("(detached)") + "`");
    if (stat->upstream && !stat->upstream->empty()) lines.push_back("- upstream: `" + *stat->upstream + "`");
    lines.push_back(std::string("- working tree: ") + (stat->dirty ? "**dirty**" : "clean") + " " +
                    "(staged=" + std::to_string(stat->staged_count) + ", unstaged=" +
                    std::to_string(stat->unstaged_count) + ", untracked=" + std::to_string(stat->untracked_count) + ")");
    lines.push_back("- unpushed commits ahead of upstream: **" + std::to_string(stat->unpushed_count) + "**");
    if (stat->last_commit) {
        lines.push_back("- last commit: `" + str::slice_units(stat->last_commit->sha, 8) + "` at " +
                        stat->last_commit->iso + " — " + stat->last_commit->subject);
    }
    try {
        injector.write_skill(
            "lictor-session-state",
            render_skill_md({"lictor-session-state",
                             "Live git snapshot for the current Lictor-wrapped session (auto-refreshed)",
                             str::join(lines, "\n")}));
    } catch (...) {
        // best-effort
    }
}

}  // namespace lictor
