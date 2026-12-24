// Domain: session-coordination
// src/runtime-model-effort.ts
#include "lictor/runtime_model_effort.hpp"

#include <map>

#include "lictor/node_path.hpp"
#include "lictor/rt.hpp"

namespace lictor {

Json RuntimeModelEffortResult::to_json() const {
    Json o = Json::object();
    o.set("ok", ok);
    o.set("status", status);
    if (ok) {
        o.set("message", message.value_or(""));
    } else {
        o.set("error", error.value_or(""));
        if (message) o.set("message", *message);
    }
    return o;
}

namespace {

// /^[A-Za-z0-9][A-Za-z0-9._:-]{0,99}$/u
bool valid_model(const std::string& m) {
    if (m.empty() || m.size() > 100) return false;
    const auto alnum = [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!alnum(static_cast<unsigned char>(m[0]))) return false;
    for (std::size_t i = 1; i < m.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(m[i]);
        if (!(alnum(c) || c == '.' || c == '_' || c == ':' || c == '-')) return false;
    }
    return true;
}

bool claude_effort(const std::string& e) {
    return e == "low" || e == "medium" || e == "high" || e == "xhigh" || e == "max";
}

// pendingSwitches (WeakMap<PtyWriter, Promise<void>>); touched under the js lock.
std::map<const void*, rt::Deferred<bool>>& pending_switches() {
    static std::map<const void*, rt::Deferred<bool>> m;
    return m;
}

void queue_claude_switch(const PtyWrite& write, const void* key, const std::string& model, const std::string& effort) {
    auto& pending = pending_switches();
    std::optional<rt::Deferred<bool>> previous;
    if (const auto it = pending.find(key); it != pending.end()) previous = it->second;
    rt::Deferred<bool> current;
    // current.catch(() => {}): later requests are released whether this one fails or not.
    pending.insert_or_assign(key, current);
    if (previous) previous->get();
    try {
        write("/model " + model + "\r");
        rt::sleep_ms(200);
        write("/effort " + effort + "\r");
    } catch (...) {
        current.resolve(false);
        throw;
    }
    current.resolve(true);
}

}  // namespace

RuntimeModelEffortResult apply_runtime_model_effort(const RuntimeModelEffortInput& input) {
    RuntimeModelEffortResult r;
    if (!input.write) {
        r.status = 503;
        r.error = "pty_not_available";
        return r;
    }
    const std::string model = str::trim(input.request.model);
    const std::string effort = node_path::win32::js_to_lower(str::trim(input.request.effort));
    if (!valid_model(model)) {
        r.status = 400;
        r.error = "invalid_model";
        return r;
    }
    if (input.provider && *input.provider == "codex") {
        r.status = 409;
        r.error = "interactive_selection_required";
        r.message = "Codex TUI の /model は選択画面です。model=" + model + ", effort=" + effort +
                    " を手動選択するか、この設定で再Spawnしてください。";
        return r;
    }
    if (!input.provider || *input.provider != "claude") {
        r.status = 409;
        r.error = "provider_runtime_switch_unsupported";
        return r;
    }
    if (!claude_effort(effort)) {
        r.status = 400;
        r.error = "invalid_effort";
        return r;
    }
    queue_claude_switch(input.write, input.writer_key, model, effort);
    r.ok = true;
    r.status = 200;
    r.message = "Claude model=" + model + ", effort=" + effort + " への切替コマンドを送信しました。";
    return r;
}

}  // namespace lictor
