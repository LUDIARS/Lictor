// Domain: context-injection
#include "lictor/pending_tasks.hpp"

#include <regex>
#include <span>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/numeric.hpp"

namespace lictor {

namespace {
constexpr const char* kSkillName = "lictor-pending-tasks";
constexpr std::size_t kPayloadPreviewLength = 200;

std::string truncate(const std::string& s, std::size_t max) {
    if (str::utf16_length(s) <= max) return s;
    return str::slice_units(s, max - 1) + "…";
}

std::string render_raw(const Json& task, PendingStatInstructions& instructions) {
    const Json* payload = task.find("payload");
    if (!payload) return "";
    const std::string json = js::stringify(*payload);
    const std::string preview = "\n   payload: " + truncate(json, kPayloadPreviewLength);
    if (str::utf16_length(json) <= kPayloadPreviewLength) return preview;
    const auto id = instructions.remember(task);
    if (!id) return preview;
    return preview + "\n   指示全文は自セッションの sidecar (127.0.0.1、LICTOR_PORT) に `GET " +
           std::string(kPendingStatInstructionsPath) + *id + "` で取得できます。";
}

std::string render_tasks_body(std::span<const Json> tasks, PendingStatInstructions& instructions) {
    if (tasks.empty()) return "_No pending tasks. Other sessions / services have not queued anything for you._";
    std::vector<std::string> lines;
    lines.push_back(std::to_string(tasks.size()) + " pending task" + (tasks.size() == 1 ? "" : "s") + ":\n");
    for (const auto& t : tasks) {
        const Json* created = t.find("created_at");
        const std::string when = created && js::truthy(*created) ? " (queued " + js::to_string(*created) + ")" : "";
        const std::string payload = render_task_payload(t, instructions);
        const Json* kind = t.find("kind");
        const Json* id = t.find("id");
        lines.push_back("1. **[" + (kind ? js::to_string(*kind) : "undefined") + "]** `" +
                        (id ? js::to_string(*id) : "undefined") + "`" + when + payload);
    }
    return str::join(lines, "\n");
}
}  // namespace

std::string render_task_payload(const Json& task, PendingStatInstructions& instructions) {
    return contract::observe<std::string>(
        {"C-8", "f340f33e", "src/pending-tasks.ts:60"}, {}, [&] { return render_raw(task, instructions); },
        [&](const std::string& result) -> contract::Verdict {
            const Json* payload = task.find("payload");
            if (!payload) return result.empty() ? contract::Verdict{} : "payload was added for a task without one";
            const std::string json = js::stringify(*payload);
            const std::size_t len = str::utf16_length(json);
            const std::string preview = len <= 200 ? json : str::slice_units(json, 199) + "…";
            const std::string prefix = "\n   payload: " + preview;
            const Json& trigger = payload->at("trigger");
            const bool periodical = task.at("kind") == Json("stat-collect") &&
                                    (trigger == Json("interval") || trigger == Json("idle"));
            const Json* raw_id = task.find("id");
            const std::string id = raw_id ? js::to_string(*raw_id) : "undefined";
            const Json* full = payload->find("instructions");
            static const std::regex id_re(R"(^[1-9]\d{0,15}$)");
            const bool retrievable = periodical && len > 200 && std::regex_match(id, id_re) && full &&
                                     full->is_string() && !full->as_string().empty() &&
                                     full->as_string().size() <= 32 * 1024;
            if (!retrievable) return result == prefix ? contract::Verdict{} : "ordinary payload preview changed";
            return str::starts_with(result, prefix + "\n") && result.find("LICTOR_PORT") != std::string::npos &&
                           result.find("GET /v1/pending-tasks/stat-collect/" + id) != std::string::npos &&
                           instructions.get(id) == full->as_string()
                       ? contract::Verdict{}
                       : "truncated periodic instructions have no usable retrieval hint";
        });
}

int refresh_pending_tasks_skill(ConcordiaClient& client, const std::string& session_id, SkillInjector& injector,
                                PendingStatInstructions& instructions) {
    std::vector<Json> tasks;
    try {
        tasks = client.pending_tasks(session_id).tasks;
    } catch (...) {
        return -1;  // network error, leave skill alone
    }
    const std::string body = render_tasks_body(tasks, instructions);
    try {
        injector.write_skill(kSkillName,
                             render_skill_md({kSkillName,
                                              "Pending tasks queued for this session (" + std::to_string(tasks.size()) +
                                                  " open)",
                                              body}));
    } catch (...) {
    }
    return checked_narrow<int>(tasks.size());
}

}  // namespace lictor
