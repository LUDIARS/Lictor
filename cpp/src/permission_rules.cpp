// Domain: permission-governance
// src/permission-rules.ts
#include "lictor/permission_rules.hpp"

#include <regex>
#include <stdexcept>

#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

Json RuleMatch::to_json() const {
    return Json::object({{"effect", effect}, {"rule", rule}, {"source", source}});
}

namespace {

std::vector<std::string> read_string_array(const Json* value) {
    std::vector<std::string> out;
    if (!value || !value->is_array()) return out;
    for (const Json& v : value->items()) {
        if (v.is_string()) out.push_back(v.as_string());
    }
    return out;
}

// specifier.replace(/[.+^${}()|[\]\\]/g, "\\$&") then the glob substitutions.
std::regex glob_to_regexp(const std::string& specifier) {
    std::string escaped;
    for (char c : specifier) {
        if (std::string_view(".+^${}()|[]\\").find(c) != std::string_view::npos) escaped += '\\';
        escaped += c;
    }
    const std::string placeholder = "__LICTOR_GLOBSTAR__";
    std::string pattern = str::replace_all(escaped, "**", placeholder);
    pattern = str::replace_all(pattern, "*", "[^/\\\\]*");
    pattern = str::replace_all(pattern, placeholder, ".*");
    return std::regex("^" + pattern + "$", std::regex::ECMAScript);
}

bool bash_specifier_matches(const std::string& specifier, const std::string& segment) {
    if (str::ends_with(specifier, ":*")) {
        const std::string prefix = str::trim(specifier.substr(0, specifier.size() - 2));
        return segment == prefix || str::starts_with(segment, prefix + " ");
    }
    if (specifier.find('*') != std::string::npos) return std::regex_search(segment, glob_to_regexp(specifier));
    return segment == specifier;
}

}  // namespace

std::optional<PermissionRuleLayer> read_permission_layer(const std::string& path) {
    const auto raw = fsx::read_text(path);
    if (!raw) return std::nullopt;
    const auto parsed = js::parse(*raw);
    if (!parsed) return std::nullopt;
    // `parsed.permissions` on a JSON null throws in the TS (outside its try).
    if (parsed->is_null()) throw std::runtime_error("Cannot read properties of null (reading 'permissions')");
    const Json* permissions = parsed->is_object() ? parsed->find("permissions") : nullptr;
    const Json* allow = nullptr;
    const Json* deny = nullptr;
    const Json* ask = nullptr;
    if (permissions && permissions->is_object()) {
        allow = permissions->find("allow");
        deny = permissions->find("deny");
        ask = permissions->find("ask");
    }
    PermissionRuleLayer layer{path, read_string_array(allow), read_string_array(deny), read_string_array(ask)};
    if (layer.allow.empty() && layer.deny.empty() && layer.ask.empty()) return std::nullopt;
    return layer;
}

std::vector<PermissionRuleLayer> load_permission_layers(const std::string& cwd, const std::optional<std::string>& home) {
    std::vector<PermissionRuleLayer> layers;
    std::string dir = np::resolve(platform::current_dir(), {cwd});
    for (;;) {
        for (const char* name : {"settings.local.json", "settings.json"}) {
            if (auto layer = read_permission_layer(np::join({dir, ".claude", name}))) layers.push_back(std::move(*layer));
        }
        const std::string parent = np::dirname(dir);
        if (parent == dir) break;
        dir = parent;
    }
    const std::string home_dir = home ? *home : platform::home_dir();
    if (auto user_layer = read_permission_layer(np::join({home_dir, ".claude", "settings.json"}))) {
        layers.push_back(std::move(*user_layer));
    }
    return layers;
}

std::optional<ParsedRule> parse_rule(const std::string& rule) {
    const std::string trimmed = str::trim(rule);
    if (trimmed.empty()) return std::nullopt;
    static const std::regex re(R"(^([A-Za-z_][\w.-]*)\((.*)\)$)", std::regex::ECMAScript);
    std::smatch m;
    if (!std::regex_search(trimmed, m, re)) return ParsedRule{trimmed, std::nullopt};
    return ParsedRule{m[1].str(), m[2].str()};
}

std::vector<std::string> split_command_segments(const std::string& command) {
    static const std::regex sep(R"(&&|\|\||;|\|)", std::regex::ECMAScript);
    std::vector<std::string> out;
    std::sregex_token_iterator it(command.begin(), command.end(), sep, -1), end;
    // String.prototype.split keeps a trailing empty piece; trim+filter drops empties anyway.
    for (; it != end; ++it) {
        std::string segment = str::trim(it->str());
        if (!segment.empty()) out.push_back(std::move(segment));
    }
    return out;
}

bool rule_matches(const std::string& rule, const std::string& tool_name, const std::optional<Json>& tool_input) {
    const auto parsed = parse_rule(rule);
    if (!parsed) return false;
    if (parsed->tool != tool_name) return false;
    if (!parsed->specifier || *parsed->specifier == "*") return true;

    const Json empty = Json::object();
    const Json& input = tool_input && tool_input->is_object() ? *tool_input : empty;
    if (tool_name == "Bash") {
        const Json* command = input.find("command");
        if (!command || !command->is_string() || command->as_string().empty()) return false;
        // 連結コマンドは「全ての区間が当たる」 ときだけ当たったとみなす。
        const auto segments = split_command_segments(command->as_string());
        if (segments.empty()) return false;
        for (const auto& segment : segments) {
            if (!bash_specifier_matches(*parsed->specifier, segment)) return false;
        }
        return true;
    }
    std::optional<std::string> target;
    for (const char* key : {"file_path", "path", "url"}) {
        const Json* v = input.find(key);
        if (v && v->is_string()) {
            target = v->as_string();
            break;
        }
    }
    if (!target || target->empty()) return false;
    const std::string normalized = str::replace_all(*target, "\\", "/");
    std::string specifier = *parsed->specifier;
    if (str::starts_with(specifier, "//")) specifier = specifier.substr(2);
    specifier = str::replace_all(specifier, "\\", "/");
    if (specifier.find('*') != std::string::npos) return std::regex_search(normalized, glob_to_regexp(specifier));
    return normalized == specifier || str::starts_with(normalized, specifier + "/");
}

std::optional<RuleMatch> match_permission_rule(const std::vector<PermissionRuleLayer>& layers,
                                               const std::string& tool_name, const std::optional<Json>& tool_input) {
    for (const char* effect : {"deny", "ask", "allow"}) {
        for (const auto& layer : layers) {
            const std::string e = effect;
            const auto& rules = e == "deny" ? layer.deny : e == "ask" ? layer.ask : layer.allow;
            for (const auto& rule : rules) {
                if (rule_matches(rule, tool_name, tool_input)) return RuleMatch{e, rule, layer.source};
            }
        }
    }
    return std::nullopt;
}

}  // namespace lictor
