// Domain: local-agent
#pragma once
// src/local-agent/index.ts: entry of `lictor cli local-agent` (the `lictor
// local` provider runs it in a pty). Returns when the REPL closes.
namespace lictor::local_agent {

void run_local_agent();

}  // namespace lictor::local_agent
