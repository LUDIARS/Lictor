// Domain: local-agent
// src/local-agent/hooks.ts
#include "lictor/local_agent/hooks.hpp"

#include <cmath>

#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor::local_agent {

namespace {

const char* const kHookEvents[] = {"SessionStart", "UserPromptSubmit", "Stop"};
constexpr double kDefaultTimeoutMs = 10'000;

// One command; its stdout ("" on timeout / failure).
std::string run_one(const HookEntry& entry, const std::string& event, const HookContext& ctx) {
    rt::Deferred<std::string> done;
    std::shared_ptr<proc::Child> child;
    try {
        proc::SpawnOptions so;
        so.shell = true;
        child = proc::spawn(entry.command, {}, so);
    } catch (...) {
        return "";
    }
    // The child object must outlive its reader threads: keep it until exit.
    auto holder = std::make_shared<std::shared_ptr<proc::Child>>(child);
    auto out = std::make_shared<std::string>();
    child->on_stdout = [out](std::string_view d) { out->append(d); };
    child->on_stderr = [](std::string_view) {};
    child->on_exit = [done, out, holder](std::optional<int>, std::optional<int>) {
        done.resolve(encode_utf8(decode_utf8_lossy(*out)));
        rt::spawn([holder] { holder->reset(); });
    };
    child->start();
    const double ms = entry.timeout_ms.value_or(kDefaultTimeoutMs);
    const auto timer = rt::set_timeout(static_cast<int>(std::min(ms, 2147483647.0)), [child, done] {
        try {
            child->kill();
        } catch (...) {
        }
        done.resolve("");
    });

    Json payload = Json::object({{"hook_event_name", event}, {"session_id", ctx.session_id}, {"cwd", ctx.cwd}});
    if (ctx.prompt) payload.set("prompt", *ctx.prompt);
    try {
        child->write_stdin(js::stringify(payload));
        child->close_stdin();
    } catch (...) {
        // stdin が閉じていても close を待つ。
    }
    const std::string result = done.get();
    rt::clear_timer(timer);
    return result;
}

}  // namespace

HookMap load_hooks(const std::string& path) {
    if (!fsx::exists(path)) return {};
    const auto raw = fsx::read_text(path);
    if (!raw) return {};
    const auto parsed = js::parse(*raw);
    if (!parsed) return {};
    const Json* root = parsed->is_object() ? parsed->find("hooks") : nullptr;
    if (!root || !(root->is_object() || root->is_array())) return {};
    HookMap out;
    for (const char* ev : kHookEvents) {
        const Json* arr = root->is_object() ? root->find(ev) : nullptr;
        if (!arr || !arr->is_array()) continue;
        std::vector<HookEntry> entries;
        for (const Json& item : arr->items()) {
            const Json* cmd = item.is_object() ? item.find("command") : nullptr;
            if (cmd && cmd->is_string() && !str::trim(cmd->as_string()).empty()) {
                const Json* t = item.find("timeoutMs");
                std::optional<double> timeout;
                if (t && t->is_number() && t->as_number() > 0) timeout = t->as_number();
                entries.push_back({cmd->as_string(), timeout});
            }
        }
        if (!entries.empty()) out[ev] = std::move(entries);
    }
    return out;
}

std::string run_hooks(const std::string& event, const HookContext& ctx, const HookMap& hooks) {
    const auto it = hooks.find(event);
    if (it == hooks.end() || it->second.empty()) return "";
    std::vector<std::string> parts;
    for (const auto& e : it->second) {
        const std::string out = str::trim(run_one(e, event, ctx));
        if (!out.empty()) parts.push_back(out);
    }
    return str::join(parts, "\n");
}

}  // namespace lictor::local_agent
