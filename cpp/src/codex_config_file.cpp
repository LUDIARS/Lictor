// Domain: codex-runtime-bridge
// src/codex-config-file.ts
#include "lictor/codex_config_file.hpp"

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

std::optional<std::string> read_codex_config_text(const proc::Env& env) {
    const auto it = env.find("CODEX_HOME");
    std::string home = it != env.end() ? str::trim(it->second) : "";
    if (home.empty()) home = node_path::native::join({platform::home_dir(), ".codex"});
    return fsx::read_text(node_path::native::join({home, "config.toml"}));
}

}  // namespace lictor
