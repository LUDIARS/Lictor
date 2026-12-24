// Domain: structor-worktree
#include "lictor/structor/worktree_request.hpp"

#include <algorithm>
#include <map>
#include <regex>

#include "lictor/node_path.hpp"

namespace lictor::structor {

namespace {

const std::map<std::string, std::vector<std::string>>& keys() {
    static const std::map<std::string, std::vector<std::string>> k = {
        {"add", {"repo", "path", "branch"}}, {"remove", {"path"}}, {"prune", {"repo"}},
        {"link-deps", {"worktree"}},         {"branch-remove", {"repo", "branch"}}};
    return k;
}

bool has_control(const std::string& v) {
    return std::any_of(v.begin(), v.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

bool valid_path(const Json* value) {
    if (!value || !value->is_string()) return false;
    const std::string& v = value->as_string();
    const std::size_t len = str::utf16_length(v);
    return len > 0 && len <= kPathMaxChars && v == str::trim(v) && !str::starts_with(v, "-") && !has_control(v) &&
           (node_path::win32::is_absolute(v) || node_path::is_absolute(v));
}

bool valid_branch(const Json* value) {
    if (!value || !value->is_string()) return false;
    const std::string& v = value->as_string();
    static const std::regex re("^[A-Za-z0-9][A-Za-z0-9._/-]{0,199}$");
    return std::regex_match(v, re) && v.find("..") == std::string::npos && v.find("//") == std::string::npos &&
           !str::ends_with(v, "/") && !str::ends_with(v, ".") && !str::ends_with(v, ".lock");
}

}  // namespace

Json WorktreeRequest::to_json() const {
    Json j = Json::object({{"op", op}});
    if (op == "add") {
        j.set("repo", repo);
        j.set("path", path);
        j.set("branch", branch);
    } else if (op == "remove") {
        j.set("path", path);
    } else if (op == "prune") {
        j.set("repo", repo);
    } else if (op == "link-deps") {
        j.set("worktree", worktree);
    } else if (op == "branch-remove") {
        j.set("repo", repo);
        j.set("branch", branch);
    }
    return j;
}

bool is_worktree_op_name(const Json& value) { return value.is_string() && keys().count(value.as_string()) > 0; }

WorktreeParse parse_worktree_request(const Json& body) {
    if (!body.is_object()) return {false, {}, "invalid_body"};
    const Json& op_v = body.at("op");
    if (!is_worktree_op_name(op_v)) return {false, {}, "unknown_op"};
    const std::string op = op_v.as_string();
    const auto& allowed = keys().at(op);
    for (const auto& [k, v] : body.members()) {
        (void)v;
        if (k != "op" && std::find(allowed.begin(), allowed.end(), k) == allowed.end()) return {false, {}, "unexpected_field"};
    }
    for (const auto& key : allowed) {
        const Json* value = body.find(key);
        const bool valid = key == "branch" ? valid_branch(value) : valid_path(value);
        if (!valid) return {false, {}, key == "branch" ? "invalid_branch" : "invalid_" + key};
    }
    WorktreeRequest r;
    r.op = op;
    auto s = [&](const char* k) { return body.at(k).as_string(); };
    if (op == "add") r.repo = s("repo"), r.path = s("path"), r.branch = s("branch");
    else if (op == "remove") r.path = s("path");
    else if (op == "prune") r.repo = s("repo");
    else if (op == "link-deps") r.worktree = s("worktree");
    else r.repo = s("repo"), r.branch = s("branch");
    return {true, r, ""};
}

std::vector<std::string> structor_args(const WorktreeRequest& r) {
    if (r.op == "add") return {"--json", "worktree", "add", r.repo, r.path, r.branch};
    if (r.op == "remove") return {"--json", "worktree", "remove", r.path};
    if (r.op == "prune") return {"--json", "worktree", "prune", r.repo};
    if (r.op == "link-deps") return {"--json", "link-deps", r.worktree};
    return {"--json", "branch", "remove", r.repo, r.branch};
}

std::optional<WorktreeRequest> build_worktree_cli_request(const std::vector<std::string>& args, const std::string& cwd) {
    if (args.empty()) return std::nullopt;
    const std::string& op = args[0];
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    auto abs = [&](const std::string& p) { return node_path::native::resolve(cwd, {p}); };
    WorktreeRequest r;
    r.op = op;
    if (op == "add" && rest.size() == 3) return r.repo = abs(rest[0]), r.path = abs(rest[1]), r.branch = rest[2], r;
    if (op == "remove" && rest.size() == 1) return r.path = abs(rest[0]), r;
    if (op == "prune" && rest.size() == 1) return r.repo = abs(rest[0]), r;
    if (op == "link-deps" && rest.size() == 1) return r.worktree = abs(rest[0]), r;
    if (op == "branch-remove" && rest.size() == 2) return r.repo = abs(rest[0]), r.branch = rest[1], r;
    return std::nullopt;
}

}  // namespace lictor::structor
