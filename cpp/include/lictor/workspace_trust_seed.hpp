// Domain: session-coordination
#pragma once
// src/workspace-trust-seed.ts
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/claude_json.hpp"

namespace lictor {

struct WorkspaceTrustSeedResult {
    bool trust_granted = false;
    int disabled_server_count = 0;
};

struct WorkspaceTrustSeedEligibility {
    bool has_registered_concordia_session = false;
    bool has_spawn_credential = false;
    std::string provider_name;
};

bool should_seed_workspace_trust(const WorkspaceTrustSeedEligibility& opts);

// fs: only exists / read_file are used. Default: the real fs.
std::vector<std::string> collect_mcp_server_names(const std::string& cwd, const ClaudeJsonFs& fs = default_claude_json_fs());

struct SeedWorkspaceTrustOptions {
    std::string cwd;
    std::optional<std::string> claude_json_path;
    std::optional<ClaudeJsonFs> fs;
};
std::optional<WorkspaceTrustSeedResult> seed_workspace_trust(const SeedWorkspaceTrustOptions& opts);

}  // namespace lictor
