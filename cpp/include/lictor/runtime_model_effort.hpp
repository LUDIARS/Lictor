// Domain: session-coordination
#pragma once
// src/runtime-model-effort.ts: /model + /effort switch on the wrapped TUI.
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"
#include "lictor/provider.hpp"

namespace lictor {

struct RuntimeModelEffortRequest {
    std::string model;
    std::string effort;
};

struct RuntimeModelEffortResult {
    bool ok = false;
    int status = 0;                      // 200 | 400 | 409 | 503
    std::optional<std::string> error;    // !ok
    std::optional<std::string> message;  // ok: always; !ok: optional
    Json to_json() const;                // { ok, status, message } / { ok, status, error, message? }
};

struct RuntimeModelEffortInput {
    std::optional<std::string> provider;  // null
    RuntimeModelEffortRequest request;
    PtyWrite write;  // empty = null
    // Identity of the pty writer (the TS WeakMap key). Switches with the same key
    // are serialized. nullptr = one shared key.
    const void* writer_key = nullptr;
};

// Blocks (releasing the js lock) while the switch is written. Throws when the
// pty write throws, like the rejected TS promise.
RuntimeModelEffortResult apply_runtime_model_effort(const RuntimeModelEffortInput& input);

}  // namespace lictor
