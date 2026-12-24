// Domain: session-coordination
// src/lictor-command.ts
//
// Port deviation: the C++ Lictor is one executable, so the hook prefix is the
// quoted proc::self_exe() alone instead of `"<node>" "<bin/lictor.mjs>"`.
#include "lictor/lictor_command.hpp"

#include "lictor/jsutil.hpp"
#include "lictor/platform.hpp"
#include "lictor/process.hpp"

namespace lictor {

std::string quote_for_hook_shell(const std::string& path) {
    std::string out = "\"";
    for (char c : path) {
        if (c == '\\') out += '/';
        else if (c == '"') out += "\\\"";
        else out += c;
    }
    out += '"';
    return out;
}

std::string build_lictor_command(const std::string& node_path, const std::optional<std::string>& bin_path) {
    if (!bin_path || bin_path->empty() || node_path.empty()) return "lictor";
    return quote_for_hook_shell(node_path) + " " + quote_for_hook_shell(*bin_path);
}

std::optional<std::string> resolve_lictor_bin() {
    try {
        const std::string exe = proc::self_exe();
        return !exe.empty() && fsx::exists(exe) ? std::optional<std::string>(exe) : std::nullopt;
    } catch (...) {
        return std::nullopt;
    }
}

std::string current_lictor_command() {
    const auto exe = resolve_lictor_bin();
    return exe ? quote_for_hook_shell(*exe) : "lictor";
}

std::optional<std::string> resolve_native_hook_command(const std::optional<std::string>& value,
                                                       const std::function<bool(const std::string&)>& exists) {
    const std::string path = value ? str::trim(*value) : "";
    if (path.empty()) return std::nullopt;
    const bool present = exists ? exists(path) : fsx::exists(path);
    if (!present) return std::nullopt;
    return quote_for_hook_shell(path);
}

std::optional<std::string> resolve_native_hook_command() {
    return resolve_native_hook_command(platform::getenv_utf8("LICTOR_NATIVE_HOOKS"));
}

}  // namespace lictor
