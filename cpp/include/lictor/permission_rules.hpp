// Domain: permission-governance
#pragma once
// src/permission-rules.ts
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct PermissionRuleLayer {
    std::string source;  // absolute path
    std::vector<std::string> allow, deny, ask;
};

struct RuleMatch {
    std::string effect;  // "allow" | "deny" | "ask"
    std::string rule;
    std::string source;
    Json to_json() const;  // {effect, rule, source}
};

struct ParsedRule {
    std::string tool;
    std::optional<std::string> specifier;
};

std::optional<PermissionRuleLayer> read_permission_layer(const std::string& path);
// home defaults to os.homedir().
std::vector<PermissionRuleLayer> load_permission_layers(const std::string& cwd,
                                                        const std::optional<std::string>& home = std::nullopt);
std::optional<ParsedRule> parse_rule(const std::string& rule);
std::vector<std::string> split_command_segments(const std::string& command);
// tool_input nullopt = undefined.
bool rule_matches(const std::string& rule, const std::string& tool_name, const std::optional<Json>& tool_input);
std::optional<RuleMatch> match_permission_rule(std::span<const PermissionRuleLayer> layers,
                                               const std::string& tool_name, const std::optional<Json>& tool_input);

}  // namespace lictor
