// Domain: session-coordination
// src/provider-runtime-metadata.ts
#include "lictor/provider_runtime_metadata.hpp"


namespace lictor {

Json ProviderRuntimeMetadata::to_json() const {
    Json o = Json::object();
    if (effort_first) {
        if (effort) o.set("effort", *effort);
        if (model) o.set("model", *model);
    } else {
        if (model) o.set("model", *model);
        if (effort) o.set("effort", *effort);
    }
    return o;
}

namespace {

bool is_blank(const std::string& s) { return str::trim(s).empty(); }

std::optional<std::string> option_value(const std::string& arg, const std::string& option) {
    const std::string prefix = option + "=";
    if (!str::starts_with(arg, prefix)) return std::nullopt;
    const std::string value = arg.substr(prefix.size());
    return is_blank(value) ? std::string() : value;
}

std::optional<std::string> separate_option_value(const std::vector<std::string>& args, std::size_t index) {
    if (index >= args.size()) return std::nullopt;
    const std::string& value = args[index];
    if (is_blank(value) || str::starts_with(value, "--")) return std::nullopt;
    return value;
}

std::optional<std::string> codex_effort_config(const std::string& value) {
    // /^model_reasoning_effort\s*=\s*(.+)$/u on value.trim()
    const std::string t = str::trim(value);
    const std::string key = "model_reasoning_effort";
    if (!str::starts_with(t, key)) return std::nullopt;
    const std::string rest = t.substr(key.size());
    const auto eq = rest.find('=');
    // \s* between the key and '='
    if (eq == std::string::npos || !str::trim(rest.substr(0, eq)).empty()) return std::nullopt;
    // \s*(.+)$ : the value runs to the end and holds no line terminator.
    const std::string value_part = str::trim(rest.substr(eq + 1));
    if (value_part.empty()) return std::nullopt;
    if (value_part.find_first_of("\r\n") != std::string::npos ||
        value_part.find("\xE2\x80\xA8") != std::string::npos || value_part.find("\xE2\x80\xA9") != std::string::npos)
        return std::nullopt;
    const std::string raw = value_part;
    std::string unquoted = raw;
    if (raw.size() >= 1 && ((str::starts_with(raw, "\"") && str::ends_with(raw, "\"")) ||
                            (str::starts_with(raw, "'") && str::ends_with(raw, "'")))) {
        unquoted = raw.size() >= 2 ? raw.substr(1, raw.size() - 2) : std::string();
    }
    std::string out = str::trim(unquoted);
    if (out.empty()) return std::nullopt;
    return out;
}

}  // namespace

ProviderRuntimeMetadata provider_runtime_metadata(const std::string& provider_name, const std::vector<std::string>& args) {
    ProviderRuntimeMetadata metadata;
    if (provider_name != "claude" && provider_name != "codex") return metadata;
    const auto set_model = [&](const std::string& v) { metadata.model = v; };
    const auto set_effort = [&](const std::string& v) {
        if (!metadata.effort && !metadata.model) metadata.effort_first = true;
        metadata.effort = v;
    };
    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string& arg = args[index];
        if (arg == "--") break;

        if (const auto model = option_value(arg, "--model")) {
            if (!model->empty()) set_model(*model);
            continue;
        }
        if (arg == "--model") {
            if (const auto value = separate_option_value(args, index + 1)) {
                set_model(*value);
                index += 1;
            }
            continue;
        }

        if (provider_name == "claude") {
            if (const auto effort = option_value(arg, "--effort")) {
                if (!effort->empty()) set_effort(*effort);
                continue;
            }
            if (arg == "--effort") {
                if (const auto value = separate_option_value(args, index + 1)) {
                    set_effort(*value);
                    index += 1;
                }
            }
            continue;
        }

        if (const auto inline_config = option_value(arg, "--config")) {
            if (const auto effort = codex_effort_config(*inline_config)) set_effort(*effort);
            continue;
        }
        if (arg == "-c" || arg == "--config") {
            if (index + 1 < args.size() && !str::starts_with(args[index + 1], "--")) {
                if (const auto effort = codex_effort_config(args[index + 1])) set_effort(*effort);
                index += 1;
            }
        }
    }
    return metadata;
}

}  // namespace lictor
