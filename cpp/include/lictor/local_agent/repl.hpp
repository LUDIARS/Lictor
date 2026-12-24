// Domain: local-agent
#pragma once
// src/local-agent/repl.ts: the local LLM REPL. readline is replaced by a line
// reader on stdin (lines end at \n, \r or \r\n; the terminal's own cooked mode
// does echo and editing).
#include "lictor/local_agent/config.hpp"

namespace lictor::local_agent {

void run_repl(const LocalAgentConfig& cfg);

}  // namespace lictor::local_agent
