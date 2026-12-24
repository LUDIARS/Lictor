// Domain: session-coordination
#pragma once
// src/client.ts: `lictor cli <sub> ...`, the subcommands that talk to this
// session's sidecar over loopback HTTP.
#include <span>
#include <string>
#include <vector>

namespace lictor {

// runClient(args). Returns the process exit code (process.exit(n) /
// process.exitCode, 0 otherwise). A failure the TS code throws (HTTP non-200,
// sidecar unreachable, PR result unknown) propagates as std::exception whose
// what() is the JS Error message; the caller (cli.ts main().catch) prints
// "lictor: <message>" and exits 1.
int run_client(std::span<const std::string> args);

}  // namespace lictor
