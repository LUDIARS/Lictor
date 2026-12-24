// Domain: session-coordination
#include "lictor/session_secret.hpp"

#include <algorithm>
#include <vector>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace {

bool is_control(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u < 0x20 || u == 0x7f;
}

// Non-empty trimmed value that is safe as an HTTP header value.
std::optional<std::string> header_value(const std::optional<std::string>& value) {
    if (!value || value->find_first_of("\r\n") != std::string::npos) return std::nullopt;
    std::string trimmed = str::trim(*value);
    if (trimmed.empty() || std::any_of(trimmed.begin(), trimmed.end(), is_control)) return std::nullopt;
    return trimmed;
}

bool is_owner_stamp_key(std::string_view key) {
    const std::string_view want = kOwnerStampEnv;
    return std::equal(key.begin(), key.end(), want.begin(), want.end(), [](char a, char b) {
        return (a >= 'a' && a <= 'z' ? static_cast<char>(a - 'a' + 'A') : a) == b;
    });
}

std::optional<std::string> take_raw(proc::Env& env) {
    std::optional<std::string> stamp;
    for (auto it = env.begin(); it != env.end();) {
        if (!is_owner_stamp_key(it->first)) {
            ++it;
            continue;
        }
        if (!stamp) stamp = normalize_owner_stamp(it->second);
        it = env.erase(it);
    }
    return stamp;
}

const std::string* find_header(const http::Headers& headers, std::string_view name) {
    const auto it = std::find_if(headers.begin(), headers.end(), [&](const auto& h) { return h.first == name; });
    return it == headers.end() ? nullptr : &it->second;
}

}  // namespace

std::optional<std::string> normalize_owner_stamp(const std::optional<std::string>& value) {
    auto v = header_value(value);
    if (v && v->size() < kOwnerStampMinLength) return std::nullopt;
    return v;
}

std::optional<std::string> normalize_session_secret(const std::optional<std::string>& value) { return header_value(value); }

bool has_concordia_spawn_id(const std::optional<Json>& metadata) {
    const Json* raw = metadata && metadata->is_object() ? metadata->find("concordia_spawn_id") : nullptr;
    if (!raw || raw->is_null()) return false;
    return !raw->is_string() || !str::trim(raw->as_string()).empty();
}

// Contract reasons below are fixed texts: never put a value in them.

std::optional<std::string> take_owner_stamp(proc::Env& env) {
    return contract::observe<std::optional<std::string>>(
        {"C-21", "1af97a94", "src/session-secret.ts:64"}, {}, [&] { return take_raw(env); },
        [&](const std::optional<std::string>& result) -> contract::Verdict {
            if (std::any_of(env.begin(), env.end(), [](const auto& e) { return is_owner_stamp_key(e.first); }))
                return "owner stamp key remained in env";
            if (!result) return {};
            if (*result != str::trim(*result)) return "owner stamp result was not trimmed";
            if (result->size() < kOwnerStampMinLength || std::any_of(result->begin(), result->end(), is_control))
                return "invalid owner stamp was accepted";
            return {};
        });
}

std::optional<std::string> take_owner_stamp_from_process() {
    proc::Env env = proc::current_env();
    for (const auto& [key, value] : env)
        if (is_owner_stamp_key(key)) platform::unsetenv_utf8(key);
    return take_owner_stamp(env);
}

proc::Env strip_owner_stamp_env(const proc::Env& env) {
    proc::Env out = env;
    std::erase_if(out, [](const auto& e) { return is_owner_stamp_key(e.first); });
    return out;
}

http::Headers build_register_headers(const std::optional<Json>& metadata, const std::optional<std::string>& owner_stamp) {
    return contract::observe<http::Headers>(
        {"C-22", "6a5a4f34", "src/session-secret.ts:96"}, {},
        [&]() -> http::Headers {
            if (has_concordia_spawn_id(metadata)) return {};
            const auto stamp = normalize_owner_stamp(owner_stamp);
            if (!stamp) return {};
            return {{kOwnerStampHeader, *stamp}};
        },
        [&](const http::Headers& result) -> contract::Verdict {
            // content-type is added by http::request with the JSON body.
            const auto stamp = normalize_owner_stamp(owner_stamp);
            const std::string* sent = find_header(result, kOwnerStampHeader);
            if (!has_concordia_spawn_id(metadata) && stamp)
                return sent && *sent == *stamp ? contract::Verdict{}
                                               : "direct terminal register missing valid owner stamp header";
            return sent ? "owner stamp header attached when spawn id present or stamp invalid" : contract::Verdict{};
        });
}

http::Headers build_session_auth_headers(const std::optional<std::string>& session_id,
                                         const std::optional<std::string>& session_secret) {
    return contract::observe<http::Headers>(
        {"C-23", "f9598c9e", "src/session-secret.ts:114"}, {},
        [&]() -> http::Headers {
            const auto sid = header_value(session_id);
            const auto secret = normalize_session_secret(session_secret);
            if (!sid || !secret) return {};
            return {{kSessionIdHeader, *sid}, {kSessionSecretHeader, *secret}};
        },
        [&](const http::Headers& result) -> contract::Verdict {
            const auto sid = header_value(session_id);
            const auto secret = header_value(session_secret);
            if (!sid || !secret)
                return result.empty() ? contract::Verdict{} : "session auth headers emitted without complete credentials";
            if (result.size() != 2) return "session auth headers must contain only id and secret";
            const std::string* got_id = find_header(result, kSessionIdHeader);
            const std::string* got_secret = find_header(result, kSessionSecretHeader);
            return got_id && *got_id == *sid && got_secret && *got_secret == *secret
                       ? contract::Verdict{}
                       : "session auth headers did not match session id and secret";
        });
}

std::string redact_secrets(std::string_view text, std::span<const std::optional<std::string>> secrets) {
    constexpr std::string_view kMask = "[REDACTED]";
    std::string out(text);
    for (const auto& secret : secrets) {
        if (!secret || secret->empty()) continue;
        for (auto at = out.find(*secret); at != std::string::npos; at = out.find(*secret, at + kMask.size()))
            out.replace(at, secret->size(), kMask);
    }
    return out;
}

}  // namespace lictor
