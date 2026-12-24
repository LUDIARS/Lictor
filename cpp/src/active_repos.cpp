// Domain: session-coordination
#include "lictor/active_repos.hpp"

#include <map>
#include <mutex>
#include <set>

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

namespace {
std::string env_trim(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    return it == env.end() ? std::string() : str::trim(it->second);
}

std::optional<std::string> read_trimmed(const std::string& path) {
    const auto v = fsx::read_text(path);
    if (!v) return std::nullopt;
    std::string t = str::trim(*v);
    if (t.empty()) return std::nullopt;
    return t;
}

std::optional<std::string> read_git_common_dir(const std::string& repo_path) {
    try {
        proc::RunOptions o;
        o.timeout_ms = 5000;
        const auto r = proc::run("git", {"-C", repo_path, "rev-parse", "--git-common-dir"}, o);
        if (r.status != 0) return std::nullopt;
        std::string v = str::trim(r.out);
        if (v.empty()) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}
}  // namespace

std::string resolve_active_repos_dir(const proc::Env& env) {
    if (auto v = env_trim(env, "LICTOR_ACTIVE_REPOS_DIR"); !v.empty()) return v;
    if (auto v = env_trim(env, "CLAUDE_PROJECT_DIR"); !v.empty()) return np::join({v, ".claude", "state"});
    if (auto v = env_trim(env, "LUDIARS_ROOT"); !v.empty()) return np::join({v, ".claude", "state"});
    return np::join({platform::current_dir(), ".claude", "state"});
}

std::string resolve_active_repos_dir() { return resolve_active_repos_dir(proc::current_env()); }

std::string active_repos_path(const std::string& state_dir, const std::string& claude_session_id) {
    return np::join({state_dir, "active-repos-" + claude_session_id + ".txt"});
}

std::string claude_session_state_path(const std::string& state_dir, const std::string& lictor_session_id) {
    return np::join({state_dir, "claude-session-" + lictor_session_id + ".txt"});
}

std::optional<std::string> read_claude_session_id(const std::string& path) { return read_trimmed(path); }

std::string claude_transcript_state_path(const std::string& state_dir, const std::string& lictor_session_id) {
    return np::join({state_dir, "claude-transcript-" + lictor_session_id + ".txt"});
}

std::optional<std::string> read_claude_transcript_path(const std::string& path) { return read_trimmed(path); }

std::vector<std::string> read_active_repos(const std::string& file_path) {
    if (!fsx::exists(file_path)) return {};
    const auto text = fsx::read_text(file_path);
    if (!text) return {};
    std::set<std::string> seen;
    std::vector<std::string> out;
    for (auto raw : str::split(*text, "\n")) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        std::string line = str::trim(raw);
        if (line.empty() || seen.contains(line)) continue;
        seen.insert(line);
        out.push_back(line);
    }
    return out;
}

std::function<std::string(const std::string&)> create_active_repo_root_resolver(GitCommonDirReader read_common_dir) {
    if (!read_common_dir) read_common_dir = read_git_common_dir;
    struct State {
        std::mutex mu;
        std::map<std::string, std::string> cache;
    };
    auto state = std::make_shared<State>();
    return [state, read_common_dir](const std::string& repo_path) -> std::string {
        {
            std::lock_guard lock(state->mu);
            if (auto it = state->cache.find(repo_path); it != state->cache.end()) return it->second;
        }
        const auto common = read_common_dir(repo_path);
        std::string root = repo_path;
        if (common) {
            const std::string abs = np::is_absolute(*common) ? *common : np::resolve(platform::current_dir(), {repo_path, *common});
            root = np::dirname(abs);
        }
        std::lock_guard lock(state->mu);
        state->cache.emplace(repo_path, root);
        return root;
    };
}

std::vector<std::string> resolve_active_repo_roots(const std::vector<std::string>& repos) {
    static const auto resolver = create_active_repo_root_resolver();
    std::vector<std::string> roots;
    std::set<std::string> seen;
    for (const auto& repo : repos) {
        const std::string root = resolver(repo);
        std::string key = np::resolve(platform::current_dir(), {root});
#ifdef _WIN32
        key = node_path::win32::js_to_lower(key);
#endif
        if (seen.contains(key)) continue;
        seen.insert(key);
        roots.push_back(root);
    }
    return roots;
}

std::string pick_active_repo(const std::vector<std::string>& repos, const std::string& fallback) {
    return repos.empty() ? fallback : repos.back();
}

}  // namespace lictor
