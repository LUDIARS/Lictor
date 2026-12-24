// Domain: session-coordination
// src/session-dir.ts
#include "lictor/session_dir.hpp"

#include <optional>

#include "lictor/harness_hook.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

namespace {

std::optional<std::string> workspace_root_from_cwd(const std::string& cwd) {
    const auto guard = resolve_harness_guard(cwd);
    if (!guard) return std::nullopt;
    return np::dirname(np::dirname(np::dirname(*guard)));
}

std::string real_path(const std::string& path) {
    if (auto r = fsx::real_path(path)) return *r;
    return np::resolve(platform::current_dir(), {path});
}

}  // namespace

const char* session_root_unavailable_reason_name(SessionRootUnavailableReason r) {
    switch (r) {
        case SessionRootUnavailableReason::WorkspaceRootUnresolved: return "workspace-root-unresolved";
        case SessionRootUnavailableReason::WorkspaceRootNotAbsolute: return "workspace-root-not-absolute";
        case SessionRootUnavailableReason::WorkspaceRootMissing: return "workspace-root-missing";
        case SessionRootUnavailableReason::WorkspaceRootInUserHome: return "workspace-root-in-user-home";
    }
    return "workspace-root-unresolved";
}

bool is_inside_directory(const std::string& path, const std::string& parent) {
    const std::string rel = np::relative(platform::current_dir(), parent, path);
    return rel.empty() ||
           (!np::is_absolute(rel) && rel != ".." && !str::starts_with(rel, std::string("..") + np::sep));
}

SessionRootResolution resolve_session_root(const ResolveSessionRootInput& input) {
    SessionRootResolution out;
    std::optional<std::string> configured;
    for (const char* key : kWorkspaceRootEnvKeys) {
        const auto it = input.env.find(key);
        if (it == input.env.end()) continue;
        std::string v = str::trim(it->second);
        if (!v.empty()) {
            configured = v;
            break;
        }
    }
    const auto candidate = configured ? configured : workspace_root_from_cwd(input.cwd);
    if (!candidate || candidate->empty()) {
        out.reason = SessionRootUnavailableReason::WorkspaceRootUnresolved;
        return out;
    }
    if (!np::is_absolute(*candidate)) {
        out.reason = SessionRootUnavailableReason::WorkspaceRootNotAbsolute;
        return out;
    }
    const std::string here = platform::current_dir();
    const std::string workspace_root = np::resolve(here, {*candidate});
    if (!fsx::is_dir(workspace_root)) {
        out.reason = SessionRootUnavailableReason::WorkspaceRootMissing;
        return out;
    }
    if (is_inside_directory(workspace_root, np::resolve(here, {input.home})) ||
        is_inside_directory(real_path(workspace_root), real_path(input.home))) {
        out.reason = SessionRootUnavailableReason::WorkspaceRootInUserHome;
        return out;
    }
    out.ok = true;
    out.workspace_root = workspace_root;
    out.sessions_root = np::join({workspace_root, ".lictor", "sessions"});
    return out;
}

void prepare_sessions_root(const std::string& sessions_root) {
    fsx::mkdirp(sessions_root);
    const std::string ignore_path = np::join({np::dirname(sessions_root), ".gitignore"});
    const std::string current = fsx::read_text(ignore_path).value_or("");
    bool has_star = false;
    for (auto line : str::split(current, "\n")) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "*") has_star = true;
    }
    if (!has_star) fsx::write_text(ignore_path, "*\n");
}

}  // namespace lictor
