// Domain: session-coordination
#include "lictor/session_identity_env.hpp"

#include "lictor/contracts/contract_runtime.hpp"

namespace lictor {

namespace {
proc::Env pin_raw(const proc::Env& env, const std::optional<std::string>& session_id) {
    proc::Env out = env;
    for (const char* key : kSessionIdentityEnvKeys) {
        if (!session_id) out.erase(key);
        else out[key] = *session_id;
    }
    return out;
}

bool is_identity_key(const std::string& k) {
    for (const char* key : kSessionIdentityEnvKeys)
        if (k == key) return true;
    return false;
}
}  // namespace

proc::Env pin_session_identity_env(const proc::Env& env, const std::optional<std::string>& session_id) {
    return contract::observe<proc::Env>(
        {"C-5", "d28a1cc1", "src/session-identity-env.ts:25"}, {}, [&] { return pin_raw(env, session_id); },
        [&](const proc::Env& result) -> contract::Verdict {
            // Fixed diagnostics only: never include env values (they may carry credentials).
            for (const char* key : kSessionIdentityEnvKeys) {
                const auto it = result.find(key);
                if (!session_id) {
                    if (it != result.end()) return "inherited session identity kept";
                } else if (it == result.end() || it->second != *session_id) {
                    return "session identity not pinned to own id";
                }
            }
            for (const auto& [key, value] : env) {
                if (is_identity_key(key)) continue;
                const auto it = result.find(key);
                if (it == result.end() || it->second != value) return "unrelated env changed";
            }
            // The result is always a fresh copy (never the input mutated in place).
            return {};
        });
}

}  // namespace lictor
