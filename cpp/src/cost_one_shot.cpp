// Domain: transcript-observation
#include "lictor/cost_one_shot.hpp"

#include "lictor/concordia.hpp"
#include "lictor/http.hpp"
#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace np = node_path::native;

std::string cost_one_shot_queue_path(const proc::Env& env) {
    const auto it = env.find("CONCORDIA_COST_ONESHOT_QUEUE");
    const std::string explicit_path = it == env.end() ? std::string() : str::trim(it->second);
    return !explicit_path.empty() ? explicit_path
                                  : np::join({platform::current_dir(), "logs", "cost-one-shot-queue.jsonl"});
}

namespace {
proc::Env env_or_current(const std::optional<proc::Env>& env) { return env ? *env : proc::current_env(); }

http::Response post(const ConcordiaConfig& cfg, const Json& payload) {
    return http::post_json(cfg.base_url + "/v1/cost/one-shots", payload);
}
}  // namespace

void queue_cost_one_shot(const Json& payload, const std::optional<proc::Env>& env_in) {
    const proc::Env env = env_or_current(env_in);
    const std::string path = cost_one_shot_queue_path(env);
    fsx::mkdirp(np::dirname(path));
    fsx::append_text(path, js::stringify(payload) + "\n");
}

CostOneShotResult send_cost_one_shot(const Json& payload, const std::optional<proc::Env>& env_in) {
    const proc::Env env = env_or_current(env_in);
    const ConcordiaConfig cfg = load_concordia_config(env);
    if (!cfg.enabled) {
        queue_cost_one_shot(payload, env);
        return {false, true, "concordia disabled"};
    }
    try {
        const auto res = post(cfg, payload);
        if (!res.ok()) throw std::runtime_error("HTTP " + std::to_string(res.status) + ": " + res.body);
        flush_cost_one_shot_queue(env);
        return {true, false, std::nullopt};
    } catch (const std::exception& e) {
        queue_cost_one_shot(payload, env);
        return {false, true, std::string(e.what())};
    }
}

CostFlushResult flush_cost_one_shot_queue(const std::optional<proc::Env>& env_in) {
    const proc::Env env = env_or_current(env_in);
    const ConcordiaConfig cfg = load_concordia_config(env);
    const std::string path = cost_one_shot_queue_path(env);
    const auto raw = fsx::read_text(path);
    if (!raw) return {0, 0};
    std::vector<Json> pending;
    for (auto line : str::split(*raw, "\n")) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto parsed = js::parse(line);
        // JSON.parse throws on a corrupt line (the whole flush rejects).
        if (!parsed) throw std::runtime_error("Unexpected token in JSON");
        pending.push_back(std::move(*parsed));
    }
    std::vector<Json> failed;
    int flushed = 0;
    for (const auto& payload : pending) {
        try {
            const auto res = post(cfg, payload);
            if (!res.ok()) throw std::runtime_error("HTTP " + std::to_string(res.status));
            ++flushed;
        } catch (...) {
            failed.push_back(payload);
        }
    }
    if (failed.empty()) {
        fsx::write_text(path, "");
    } else {
        const std::string tmp = path + ".tmp";
        std::vector<std::string> lines;
        for (const auto& p : failed) lines.push_back(js::stringify(p));
        fsx::write_text(tmp, str::join(lines, "\n") + "\n");
        fsx::rename(tmp, path);
    }
    return {flushed, checked_narrow<int>(failed.size())};
}

}  // namespace lictor
