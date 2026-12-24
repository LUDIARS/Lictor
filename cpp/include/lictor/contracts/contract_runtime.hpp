// Domain: native-runtime
#pragma once
// Augur contract-wrap runtime (src/contracts/contract-runtime.ts). The wrapped
// function's result and exceptions pass through untouched; only the verdict is
// appended to <VESTIGIUM_LOGS_DIR or cwd/logs>/contracts.jsonl, with daily
// (JST) rotation into archive/. Arguments and results are never recorded.
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace lictor::contract {

// true / undefined -> nullopt (holds); a string is the violation reason.
using Verdict = std::optional<std::string>;

struct Spec {
    std::string contract_id;
    std::string id;
    std::string where;
};

void record(const std::string& message, const Spec& spec, const std::string& observed_at, const std::string& phase,
            const std::optional<std::string>& reason);

// Run fn, then post(result) and log the verdict. pre may be empty.
template <class R>
R observe(const Spec& spec, const std::function<Verdict()>& pre, const std::function<R()>& fn,
          const std::function<Verdict(const R&)>& post);

std::string now_iso();

template <class R>
R observe(const Spec& spec, const std::function<Verdict()>& pre, const std::function<R()>& fn,
          const std::function<Verdict(const R&)>& post) {
    const std::string at = now_iso();
    std::optional<std::string> pre_reason;
    if (pre) {
        try {
            pre_reason = pre();
        } catch (...) {
            record("contract predicate threw", spec, at, "pre", "pre predicate threw");
        }
    }
    if (pre_reason) record("contract violated", spec, at, "pre", pre_reason);
    R result = fn();
    try {
        const Verdict post_reason = post ? post(result) : Verdict{};
        if (post_reason) record("contract violated", spec, at, "post", post_reason);
        else if (!pre_reason) record("contract observed", spec, at, "ok", std::nullopt);
    } catch (...) {
        record("contract predicate threw", spec, at, "post", "post predicate threw");
    }
    return result;
}

}  // namespace lictor::contract
