// Domain: transcript-observation
// src/grok-transcript-pin.ts
#include "lictor/grok_transcript_pin.hpp"

#include <algorithm>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

namespace {

std::vector<std::string> options_before_separator(const std::vector<std::string>& args) {
    const auto sep = std::find(args.begin(), args.end(), "--");
    return std::vector<std::string>(args.begin(), sep);
}

std::optional<GrokTranscriptPin> resolve_impl(const ProviderConfig& provider, const std::vector<std::string>& args,
                                              const std::string& cwd, const proc::Env& env,
                                              const std::function<std::string()>& create_uuid) {
    if (provider.name != "grok" || !provider.supports_session_pin || !provider.session_pin_args ||
        !provider.pinned_transcript_file)
        return std::nullopt;

    const auto options = options_before_separator(args);
    bool has_explicit_id = false;
    std::optional<std::string> explicit_id;
    bool has_resume_option = false;
    for (std::size_t index = 0; index < options.size(); ++index) {
        const std::string& arg = options[index];
        const auto equals = arg.find('=');
        const std::string option = equals == std::string::npos ? arg : arg.substr(0, equals);
        if (option == "-s" || option == "--session-id") {
            if (!has_explicit_id) {
                if (equals == std::string::npos) {
                    explicit_id = index + 1 < options.size() ? std::optional<std::string>(options[index + 1]) : std::nullopt;
                } else {
                    explicit_id = arg.substr(equals + 1);
                }
            }
            has_explicit_id = true;
        } else if (option == "-r" || option == "--resume" || option == "-c" || option == "--continue" ||
                   option == "--fork-session") {
            has_resume_option = true;
        }
    }
    if (has_explicit_id) {
        if (!explicit_id || explicit_id->empty() || !provider.extract_session_id ||
            provider.extract_session_id(*explicit_id) != explicit_id)
            return std::nullopt;
        const auto path = provider.pinned_transcript_file(cwd, *explicit_id, &env);
        if (!path || path->empty()) return std::nullopt;
        return GrokTranscriptPin{{}, *path};
    }
    if (has_resume_option) return std::nullopt;

    const std::string uuid = create_uuid();
    const auto path = provider.pinned_transcript_file(cwd, uuid, &env);
    if (!path || path->empty()) return std::nullopt;
    return GrokTranscriptPin{provider.session_pin_args(uuid), *path};
}

bool starts_option(const std::string& arg, std::initializer_list<const char*> names) {
    for (const char* n : names) {
        const std::string name(n);
        if (arg == name || str::starts_with(arg, name + "=")) return true;
    }
    return false;
}

std::optional<std::string> pinned(const ProviderConfig& provider, const std::string& cwd, const std::string& uuid,
                                  const proc::Env& env) {
    if (!provider.pinned_transcript_file) return std::nullopt;
    return provider.pinned_transcript_file(cwd, uuid, &env);
}

bool is_uuid_like(const ProviderConfig& provider, const std::string& id) {
    return !id.empty() && provider.extract_session_id && provider.extract_session_id(id) == id;
}

// src/contracts/grok-transcript-pin.contract.ts
contract::Verdict post_check(const std::optional<GrokTranscriptPin>& result, const ProviderConfig& provider,
                             const std::vector<std::string>& args, const std::string& cwd, const proc::Env& env) {
    if (provider.name != "grok" || !provider.supports_session_pin) {
        if (!result) return std::nullopt;
        return "applied Grok session pin to another provider";
    }
    const auto options = options_before_separator(args);
    for (std::size_t explicit_i = 0; explicit_i < options.size(); ++explicit_i) {
        const std::string& arg = options[explicit_i];
        if (!starts_option(arg, {"-s", "--session-id"})) continue;
        std::optional<std::string> id;
        if (arg.find('=') != std::string::npos) id = arg.substr(arg.find('=') + 1);
        else if (explicit_i + 1 < options.size()) id = options[explicit_i + 1];
        const bool uuid_ok = id && is_uuid_like(provider, *id);
        std::optional<std::string> path = uuid_ok ? pinned(provider, cwd, *id, env) : std::nullopt;
        if (path && path->empty()) path.reset();
        const bool equal = path ? (result && result->args.empty() && result->path == *path) : !result;
        if (equal) return std::nullopt;
        return "explicit Grok session ID was not preserved";
    }
    for (const auto& arg : options) {
        if (starts_option(arg, {"-r", "--resume", "-c", "--continue", "--fork-session"})) {
            if (!result) return std::nullopt;
            return "resume or fork flags must suppress automatic Grok session IDs";
        }
    }
    if (result && result->args.size() == 2 && is_uuid_like(provider, result->args[1]) &&
        result->args[0] == "--session-id" && pinned(provider, cwd, result->args[1], env) == result->path)
        return std::nullopt;
    return "new Grok session must use one UUID for both the CLI and the transcript";
}

}  // namespace

std::optional<GrokTranscriptPin> resolve_grok_transcript_pin(const ProviderConfig& provider,
                                                             const std::vector<std::string>& args,
                                                             const std::string& cwd, const proc::Env& env,
                                                             const std::function<std::string()>& create_uuid) {
    return contract::observe<std::optional<GrokTranscriptPin>>(
        {"C-16", "d4228bc5", "src/grok-transcript-pin.ts:8"}, {},
        [&] { return resolve_impl(provider, args, cwd, env, create_uuid); },
        [&](const std::optional<GrokTranscriptPin>& result) { return post_check(result, provider, args, cwd, env); });
}

}  // namespace lictor
