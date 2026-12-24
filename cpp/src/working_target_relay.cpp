// Domain: session-coordination
#include "lictor/working_target_relay.hpp"

#include "lictor/node_path.hpp"

namespace lictor {

WorkingTargetRelayResult relay_working_target(ConcordiaClient* client, const std::optional<std::string>& session_id,
                                              const std::string& repo_in, const std::optional<std::string>& branch_in) {
    WorkingTargetRelayResult r;
    const std::string repo = str::trim(repo_in);
    const std::string branch = branch_in ? str::trim(*branch_in) : std::string();
    if (repo.empty() || !node_path::native::is_absolute(repo)) {
        r.status = 400;
        r.error = "repo must be an absolute path";
        return r;
    }
    if (branch.empty()) {
        r.status = 400;
        r.error = "--repo requires --branch";
        return r;
    }
    if (!client || !session_id || session_id->empty()) {
        r.status = 503;
        r.error = "Concordia session is not bound";
        return r;
    }
    try {
        const Json reply = client->add_working_target(*session_id, repo, branch);
        const Json* reg = reply.is_object() ? reply.find("registration") : nullptr;
        r.ok = true;
        r.registration = reg ? *reg : Json(nullptr);
        return r;
    } catch (const std::exception& e) {
        r.status = 502;
        r.error = e.what();
        return r;
    }
}

}  // namespace lictor
