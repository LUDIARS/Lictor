// Domain: structor-worktree
#include "lictor/structor/structor_runner.hpp"

#include "lictor/node_path.hpp"

namespace lictor::structor {

namespace {
constexpr std::size_t kOutputMaxBytes = 1'000'000;
constexpr std::size_t kMessageMaxChars = 2'000;

std::string clip(const std::string& text) {
    return str::utf16_length(text) > kMessageMaxChars ? str::slice_units(text, kMessageMaxChars) + "…" : text;
}

std::string status_for(const std::optional<int>& code) {
    if (code == 0) return "done";
    if (code == 3) return "refused";
    if (code == 2) return "usage";
    return "error";
}

std::string env_trim(const proc::Env& env, const char* key) {
    const auto it = env.find(key);
    return it == env.end() ? "" : str::trim(it->second);
}
}  // namespace

Json StructorOutcome::to_json() const {
    Json j = Json::object({{"status", status}, {"exit_code", exit_code ? Json(*exit_code) : Json(nullptr)}});
    if (operation) j.set("operation", *operation);
    if (result) j.set("result", *result);
    if (error) j.set("error", Json::object({{"code", error->first}, {"message", error->second}}));
    return j;
}

std::optional<std::string> resolve_structor_path(const proc::Env& env, bool windows) {
    const std::string explicit_bin = env_trim(env, "LICTOR_STRUCTOR_BIN");
    if (!explicit_bin.empty()) return explicit_bin;
    if (!windows) return std::nullopt;
    const std::string local = env_trim(env, "LOCALAPPDATA");
    if (local.empty()) return std::nullopt;
    return node_path::win32::join({local, "Structor", "bin", "structor.exe"});
}

ExecOutput exec_structor(const std::string& file, const std::vector<std::string>& args, int timeout_ms) {
    proc::RunOptions o;
    o.timeout_ms = timeout_ms;
    o.max_buffer = kOutputMaxBytes;
    const proc::RunResult r = proc::run(file, args, o);
    ExecOutput out{r.status, r.out, r.err, std::nullopt};
    if (r.error) {
        out.code.reset();
        out.spawn_error = r.error->find("ENOENT") != std::string::npos ? "ENOENT" : "EUNKNOWN";
    } else if (r.timed_out || r.overflow) {
        // execFile kills the child on timeout and on maxBuffer overflow (err.killed).
        out.code.reset();
        out.spawn_error = "ETIMEDOUT";
    } else if (!r.status) {
        out.code.reset();
    }
    return out;
}

StructorOutcome classify_structor_output(const ExecOutput& output) {
    if (output.spawn_error) {
        const std::string& e = *output.spawn_error;
        const std::string code = e == "ENOENT" ? "structor_not_found" : e == "ETIMEDOUT" ? "structor_outcome_unknown" : "structor_spawn_failed";
        return {e == "ENOENT" ? "unavailable" : "error", std::nullopt, std::nullopt, std::nullopt, std::make_pair(code, e)};
    }
    const std::string status = status_for(output.code);
    const auto value = js::parse(str::trim(output.out));
    if (!value || !value->is_object()) {
        const std::string msg = str::trim(output.err).empty() ? str::trim(output.out) : str::trim(output.err);
        return {status == "done" ? "error" : status, output.code, std::nullopt, std::nullopt,
                std::make_pair(std::string("unreadable_output"), clip(msg))};
    }
    StructorOutcome o{status, output.code, std::nullopt, std::nullopt, std::nullopt};
    if (const Json* op = value->find("operation"); op && op->is_string()) o.operation = op->as_string();
    if (const Json* r = value->find("result")) o.result = *r;
    if (const Json* e = value->find("error"); e && (e->is_object() || e->is_array())) {
        const Json* c = e->find("code");
        const Json* m = e->find("message");
        o.error = std::make_pair(c && c->is_string() ? c->as_string() : std::string("unknown"),
                                 m && m->is_string() ? clip(m->as_string()) : std::string());
    }
    return o;
}

StructorOutcome run_structor(const std::vector<std::string>& args, const proc::Env& env, const ExecFn& exec, int timeout_ms) {
    const auto file = resolve_structor_path(env);
    if (!file)
        return {"unavailable", std::nullopt, std::nullopt, std::nullopt,
                std::make_pair(std::string("structor_not_configured"), std::string("set LICTOR_STRUCTOR_BIN or install Structor"))};
    return classify_structor_output(exec ? exec(*file, args, timeout_ms) : exec_structor(*file, args, timeout_ms));
}

int http_status_for(const StructorOutcome& o) {
    if (o.status == "done") return 200;
    if (o.status == "refused") return 409;
    if (o.status == "usage") return 400;
    if (o.status == "unavailable") return 503;
    return 502;
}

}  // namespace lictor::structor
