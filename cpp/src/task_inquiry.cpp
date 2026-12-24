// Domain: ask-marker-relay
#include "lictor/task_inquiry.hpp"

namespace lictor {

std::string build_task_inquiry_context(const TaskInquirySnapshot& s) {
    std::vector<std::string> lines;
    lines.push_back("active repos: " + (s.active_repos.empty() ? std::string("none") : str::join(s.active_repos, ", ")));
    lines.push_back("branch: " + s.branch.value_or("unknown"));
    lines.push_back(std::string("uncommitted changes: ") + (s.has_uncommitted_changes ? "yes" : "no"));
    lines.push_back("recent PR: " + (s.recent_pr ? "#" + str::num(s.recent_pr->number) + " (" + s.recent_pr->outcome + ")"
                                                 : std::string("none")));
    lines.push_back("current task: " + s.task.value_or("none"));
    return str::join(lines, "\n");
}

void report_task_inquiry(ConcordiaClient* client, const std::optional<std::string>& session_id,
                         const TaskInquirySnapshot& snapshot) {
    if (!client || !session_id || session_id->empty()) return;
    try {
        ConcordiaInquiryPayload p;
        p.session_id = *session_id;
        p.context = build_task_inquiry_context(snapshot);
        client->inquiry(p);
    } catch (...) {
        // The wrapped session continues even when Cc lacks the API.
    }
}

}  // namespace lictor
