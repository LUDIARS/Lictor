// Domain: bridge-attach
#pragma once
// src/attach/attach-hook.ts: `lictor cli attach-hook` (SessionStart). Starts a
// headless `lictor attach` for Remote Control sessions. Always exits 0.
//
// Port difference: the TS spawned `node bin/lictor.mjs attach ...`; the C++
// build spawns its own executable (resolve_lictor_bin) with the same args.
#include <optional>
#include <string>

#include "lictor/attach/attach_registry.hpp"

namespace lictor::attach {

std::string render_attached_context(const AttachRecord& record, const std::optional<std::string>& inbox_dir);
// The stdout line (without "\n"), if any. Throws on bad JSON input.
std::optional<std::string> handle_attach_hook(const std::string& raw, const proc::Env& env, const std::string& cwd);
// Reads stdin, writes stdout / stderr; returns the exit code (always 0).
int run_attach_hook();

}  // namespace lictor::attach
