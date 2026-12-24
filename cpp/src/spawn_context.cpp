// Domain: session-coordination
#include "lictor/spawn_context.hpp"

namespace lictor {

Json concordia_spawn_session_metadata(const proc::Env& env) {
    auto get = [&](const char* k) -> std::string {
        const auto it = env.find(k);
        return it == env.end() ? std::string() : str::trim(it->second);
    };
    const std::string spawn_id = get(kConcordiaSpawnIdEnv);
    const std::string cwd_mode = get(kConcordiaSpawnCwdModeEnv);
    if (spawn_id.empty() || (cwd_mode != "provided" && cwd_mode != "omitted")) return Json::object();
    return Json::object({{"concordia_spawn_id", spawn_id}, {"concordia_spawn_cwd_mode", cwd_mode}});
}

Json concordia_spawn_session_metadata() { return concordia_spawn_session_metadata(proc::current_env()); }

}  // namespace lictor
