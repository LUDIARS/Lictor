// Domain: local-agent
// src/local-agent/index.ts
#include "lictor/local_agent/index.hpp"

#include "lictor/local_agent/config.hpp"
#include "lictor/local_agent/repl.hpp"

namespace lictor::local_agent {

void run_local_agent() {
    const LocalAgentConfig cfg = load_local_agent_config();
    run_repl(cfg);
}

}  // namespace lictor::local_agent
