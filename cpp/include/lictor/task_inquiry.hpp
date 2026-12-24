// Domain: ask-marker-relay
#pragma once
// src/task-inquiry.ts
#include <optional>
#include <string>
#include <vector>

#include "lictor/concordia.hpp"

namespace lictor {

struct RecentPr {
    double number = 0;
    std::string outcome;
};

struct TaskInquirySnapshot {
    std::vector<std::string> active_repos;
    std::optional<std::string> branch;
    bool has_uncommitted_changes = false;
    std::optional<RecentPr> recent_pr;
    std::optional<std::string> task;
};

std::string build_task_inquiry_context(const TaskInquirySnapshot& snapshot);
// Best-effort; never throws.
void report_task_inquiry(ConcordiaClient* client, const std::optional<std::string>& session_id,
                         const TaskInquirySnapshot& snapshot);

}  // namespace lictor
