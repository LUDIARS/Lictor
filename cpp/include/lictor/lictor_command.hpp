// Domain: session-coordination
#pragma once
// src/lictor-command.ts: the command prefix hooks use to call Lictor itself.
//
// Port deviation: the TS prefix is `"<node>" "<bin/lictor.mjs>"`. In the C++
// build Lictor is a single executable, so current_lictor_command() quotes
// proc::self_exe() alone (same quoting rules), and resolve_lictor_bin() returns
// that executable: callers spawn it directly (no interpreter in front).
#include <functional>
#include <optional>
#include <string>

namespace lictor {

// "\"" + path with \ -> / and " -> \" + "\""
std::string quote_for_hook_shell(const std::string& path);
// buildLictorCommand(nodePath, binPath): `lictor` when either is missing/empty.
std::string build_lictor_command(const std::string& node_path, const std::optional<std::string>& bin_path);
// The running lictor executable when it exists, else nullopt.
std::optional<std::string> resolve_lictor_bin();
// Prefix for hooks: quoted self_exe, or `lictor` when it cannot be found.
std::string current_lictor_command();
// LICTOR_NATIVE_HOOKS -> quoted path when set and existing, else nullopt.
std::optional<std::string> resolve_native_hook_command(const std::optional<std::string>& value,
                                                       const std::function<bool(const std::string&)>& exists = {});
std::optional<std::string> resolve_native_hook_command();  // process.env.LICTOR_NATIVE_HOOKS

}  // namespace lictor
