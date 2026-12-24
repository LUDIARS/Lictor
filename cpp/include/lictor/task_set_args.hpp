// Domain: session-coordination
#pragma once
// src/task-set-args.ts
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

struct TaskSetPayload {
    std::optional<std::string> repo;
    std::optional<std::string> branch;
    std::optional<std::string> desc;
};
struct TaskSetParse {
    bool ok = false;
    bool help = false;
    TaskSetPayload payload;
    std::string usage;  // when help
    std::string error;  // when !ok && !help
};
extern const char* const kTaskSetUsage;
TaskSetParse parse_task_set_args(std::span<const std::string> args, const std::string& cwd);

}  // namespace lictor
