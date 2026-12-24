// Domain: bridge-attach
// src/attach/attach-args.ts
#include "lictor/attach/attach_args.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <stdexcept>

namespace lictor::attach {

namespace {

const char* const kFlags[] = {"--claude-session-id", "--claude-pid", "--cwd", "--transcript", "--kind", "--model"};

}  // namespace

std::vector<std::string> build_attach_args(const AttachTarget& target) {
    std::vector<std::string> args = {"attach",       "--claude-session-id", target.claude_session_id,
                                     "--claude-pid", std::to_string(target.claude_pid),
                                     "--cwd",        target.cwd};
    if (target.transcript_path && !target.transcript_path->empty()) {
        args.insert(args.end(), {"--transcript", *target.transcript_path});
    }
    if (target.environment_kind && !target.environment_kind->empty()) {
        args.insert(args.end(), {"--kind", *target.environment_kind});
    }
    if (target.model && !target.model->empty()) args.insert(args.end(), {"--model", *target.model});
    return args;
}

AttachTarget parse_attach_args(const std::vector<std::string>& argv) {
    std::map<std::string, std::string> values;
    for (std::size_t i = 0; i < argv.size(); i += 2) {
        const std::string& flag = argv[i];
        const bool known = std::any_of(std::begin(kFlags), std::end(kFlags), [&](const char* f) { return flag == f; });
        if (!known || i + 1 >= argv.size()) throw std::runtime_error("invalid attach argument: " + flag);
        values[flag] = argv[i + 1];
    }
    auto get = [&](const char* key) -> std::optional<std::string> {
        const auto it = values.find(key);
        return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    const auto sid = get("--claude-session-id");
    if (!sid || !is_valid_claude_session_id(*sid)) throw std::runtime_error("--claude-session-id is required");
    const std::string pid_raw = get("--claude-pid").value_or("");
    const bool digits = !pid_raw.empty() &&
                        std::all_of(pid_raw.begin(), pid_raw.end(), [](char c) { return c >= '0' && c <= '9'; });
    const double pid = digits ? std::strtod(pid_raw.c_str(), nullptr) : 0;
    if (!digits || !(pid > 0) || pid > 9007199254740991.0) throw std::runtime_error("--claude-pid is required");
    const auto cwd = get("--cwd");
    if (!cwd || cwd->empty()) throw std::runtime_error("--cwd is required");
    AttachTarget t;
    t.claude_session_id = *sid;
    t.claude_pid = static_cast<long long>(pid);
    t.cwd = *cwd;
    t.transcript_path = get("--transcript");
    t.environment_kind = get("--kind");
    t.model = get("--model");
    return t;
}

}  // namespace lictor::attach
