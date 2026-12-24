// Domain: session-coordination
#include "lictor/task_set_args.hpp"

#include <algorithm>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"

namespace lictor {

namespace np = node_path::native;

const char* const kTaskSetUsage =
    "usage: lictor cli task set [--repo <checkout>] [--branch <b>] [--desc <text>]\n"
    "  --repo <checkout>  add a registration for that git checkout (relative paths resolve against the cwd).\n"
    "                     Without --branch, the checkout's current branch is used.\n"
    "  --branch <b>       branch to register.\n"
    "  --desc <text>      task description. It takes every remaining word, so put --repo / --branch before it.";

namespace {
TaskSetParse parse_raw(const std::vector<std::string>& args, const std::string& cwd) {
    TaskSetParse r;
    TaskSetPayload& p = r.payload;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& tok = args[i];
        if (tok == "--help" || tok == "-h") {
            r.help = true;
            r.usage = kTaskSetUsage;
            return r;
        } else if (tok == "--branch" && i + 1 < args.size()) {
            p.branch = args[++i];
        } else if (tok == "--repo" && i + 1 < args.size()) {
            p.repo = np::resolve(cwd, {args[++i]});
        } else if (tok == "--desc" && i + 1 < args.size()) {
            p.desc = str::join(std::vector<std::string>(args.begin() + static_cast<long>(i) + 1, args.end()), " ");
            break;
        } else {
            r.error = "lictor cli task set: unexpected arg '" + tok + "'\n" + kTaskSetUsage;
            return r;
        }
    }
    if (!p.repo && !p.branch && !p.desc) {
        r.error = kTaskSetUsage;
        return r;
    }
    r.ok = true;
    return r;
}
}  // namespace

TaskSetParse parse_task_set_args(const std::vector<std::string>& args, const std::string& cwd) {
    return contract::observe<TaskSetParse>(
        {"C-3", "fa73330d", "src/task-set-args.ts:30"}, {}, [&] { return parse_raw(args, cwd); },
        [&](const TaskSetParse& result) -> contract::Verdict {
            for (std::size_t i = 0; i < args.size(); ++i) {
                if ((args[i] == "--help" || args[i] == "-h") &&
                    std::find(args.begin(), args.begin() + static_cast<long>(i), "--desc") == args.begin() + static_cast<long>(i)) {
                    return !result.ok && result.help && result.usage.find("--repo") != std::string::npos
                               ? contract::Verdict{}
                               : "help usage mismatch";
                }
            }
            if (!result.ok) {
                if (result.help) return "unexpected help";
                return result.error.find("--repo") != std::string::npos ? contract::Verdict{} : "rejection without usage";
            }
            if (result.payload.repo && !np::is_absolute(*result.payload.repo)) return "repo not absolute";
            const auto d = std::find(args.begin(), args.end(), "--desc");
            if (d != args.end()) {
                const std::string tail = str::join(std::vector<std::string>(d + 1, args.end()), " ");
                if (result.payload.desc != tail) return "desc did not take trailing words";
            }
            return {};
        });
}

}  // namespace lictor
