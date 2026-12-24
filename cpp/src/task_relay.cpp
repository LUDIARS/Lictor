// Domain: session-coordination
#include "lictor/task_relay.hpp"

#include "lictor/concordia_types.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {
constexpr const char* kSkillName = "lictor-current-task";

std::string render_body(const TaskState& state, const std::string& source) {
    std::vector<std::string> lines;
    lines.push_back("Last update: " + state.updated_at.value_or("(unset)") + " (source: " + source + ")");
    lines.push_back("");
    lines.push_back("- branch: `" + state.branch.value_or("(unknown)") + "`");
    lines.push_back("- description: " + (state.desc && !state.desc->empty()
                                             ? "**" + *state.desc + "**"
                                             : std::string("_(none set — run `lictor cli task set --desc \"...\"`)_")));
    return str::join(lines, "\n");
}
}  // namespace

TaskState new_task_state() { return {}; }

Json TaskState::to_json() const {
    return Json::object(
        {{"branch", json_opt_string(branch)}, {"desc", json_opt_string(desc)}, {"updatedAt", json_opt_string(updated_at)}});
}

TaskState relay_task(const RelayTaskOptions& opts) {
    const std::optional<std::string> branch = opts.branch ? *opts.branch : opts.state.branch;
    const std::optional<std::string> desc = opts.desc ? *opts.desc : opts.state.desc;
    const bool branch_changed = branch != opts.state.branch;
    const bool desc_changed = desc != opts.state.desc;
    if (!branch_changed && !desc_changed) return opts.state;

    TaskState next{branch, desc, rt::iso_now()};

    if (opts.client && opts.session_id && !opts.session_id->empty()) {
        try {
            SessionPatch patch;
            if (branch && !branch->empty()) patch.branch = *branch;
            if (desc && !desc->empty()) patch.current_task = *desc;
            if (patch.branch || patch.current_task) opts.client->patch_session(*opts.session_id, patch, kRelayTimeoutMs);
            ConcordiaEventPayload ev;
            ev.kind = "lictor.task.changed";
            ev.payload = Json::object({{"branch", json_opt_string(branch)},
                                       {"desc", json_opt_string(desc)},
                                       {"source", opts.source},
                                       {"ts", *next.updated_at}});
            opts.client->event(*opts.session_id, ev, kRelayTimeoutMs);
        } catch (...) {
            // best-effort; skill update still proceeds below
        }
    }

    if (opts.injector) {
        try {
            opts.injector->write_skill(
                kSkillName,
                render_skill_md({kSkillName,
                                 std::string("Current task claimed by this Lictor-wrapped session") +
                                     (branch && !branch->empty() ? " (branch " + *branch + ")" : ""),
                                 render_body(next, opts.source)}));
        } catch (...) {
        }
    }
    return next;
}

void seed_task_protocol_skill(SkillInjector& injector) {
    const std::string body =
        "When the user asks for an implementation, use the Cc-backed implementation\n"
        "fast path. It resolves the repository, origin, checkout branch, and project code\n"
        "from cwd, so do not search PROJECT-CODES.md or assemble a manual claim first.\n"
        "\n"
        "```sh\n"
        "lictor cli implement begin --task \"Cernere auth bug fix (#142)\"\n"
        "```\n"
        "\n"
        "Use `lictor cli implement service <code> <start|stop|restart>` for a\n"
        "service operation and `lictor cli implement review` after committing.\n"
        "Cc batches testing claim/release and Revisor submit/retry over their existing state\n"
        "for 60 seconds.\n"
        "\n"
        "Do not enable this workflow for ordinary conversation, investigation,\n"
        "consultation, or judgment sessions. Those sessions keep their normal freedom.\n"
        "\n"
        "The lower-level `lictor cli task set` remains available for non-implementation\n"
        "coordination and compatibility.\n";
    try {
        injector.write_skill("lictor-task-protocol",
                             render_skill_md({"lictor-task-protocol",
                                              "Use implementation fast paths without manual project-code or endpoint lookup",
                                              body}));
    } catch (...) {
    }
}

}  // namespace lictor
