// Domain: codex-runtime-bridge
// src/codex-launch-policy.ts
#include "lictor/codex_launch_policy.hpp"

#include <regex>
#include <stdexcept>

#include "lictor/js_json.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

std::optional<CodexSandboxMode> codex_sandbox_from_env(const proc::Env& env) {
    const auto it = env.find(kCodexSandboxEnv);
    const std::string raw = it != env.end() ? str::trim(it->second) : "";
    if (raw.empty()) return std::nullopt;
    if (raw != "read-only" && raw != "workspace-write" && raw != "danger-full-access") {
        throw std::runtime_error(std::string("invalid ") + kCodexSandboxEnv + "=" + raw +
                                 "; expected read-only, workspace-write or danger-full-access");
    }
    return raw;
}

std::vector<std::string> codex_sandbox_args(const std::optional<CodexSandboxMode>& sandbox) {
    if (!sandbox || sandbox->empty()) return {};
    if (*sandbox == "danger-full-access") return {"--sandbox", *sandbox, "--ask-for-approval", "never"};
    return {"--sandbox", *sandbox};
}

bool config_declares_node_repl(const std::optional<std::string>& config_text) {
    if (!config_text || config_text->empty()) return false;
    static const std::regex re(
        R"(^\s*\[\s*mcp_servers\s*\.\s*(?:node_repl|"node_repl"|'node_repl')\s*\]\s*(?:#.*)?$)",
        std::regex::ECMAScript | std::regex::multiline);
    return std::regex_search(*config_text, re);
}

std::vector<std::string> node_repl_disable_args(const std::optional<CodexSandboxMode>& sandbox, bool node_repl_declared) {
    if (!sandbox || sandbox->empty() || !node_repl_declared) return {};
    return {"-c", "mcp_servers.node_repl.enabled=false"};
}

std::vector<std::string> codex_app_server_config_args(const std::vector<std::string>& provider_args) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < provider_args.size(); ++i) {
        const std::string& arg = provider_args[i];
        const bool has_next = i + 1 < provider_args.size();
        if ((arg == "--model" || arg == "-m") && has_next) {
            out.push_back("-c");
            out.push_back("model=" + js_quote(provider_args[i + 1]));
            ++i;
        } else if (str::starts_with(arg, "--model=")) {
            out.push_back("-c");
            out.push_back("model=" + js_quote(arg.substr(8)));
        } else if ((arg == "-c" || arg == "--config" || arg == "--enable" || arg == "--disable") && has_next) {
            out.push_back(arg == "--config" ? "-c" : arg);
            out.push_back(provider_args[i + 1]);
            ++i;
        }
    }
    return out;
}

}  // namespace lictor
