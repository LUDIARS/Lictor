// Domain: transcript-observation
// src/agy-steps.ts
#include "lictor/agy_steps.hpp"

#include <regex>

#include "lictor/agy_wire.hpp"
#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

namespace {

std::optional<std::int64_t> step_timestamp(const std::optional<AgyFields>& metadata) {
    const auto created = agy_message(metadata, 1);
    const auto seconds = agy_integer(created, 1);
    const std::int64_t nanos = agy_integer(created, 2).value_or(0);
    if (!seconds || *seconds < 0 || nanos < 0 || nanos >= 1'000'000'000) return std::nullopt;
    const std::int64_t milliseconds = *seconds * 1000 + nanos / 1'000'000;
    return milliseconds <= 9007199254740991LL ? std::optional<std::int64_t>(milliseconds) : std::nullopt;
}

bool valid_tool_name(const std::string& name) {
    static const std::regex re("^[\\w./:-]{1,160}$", std::regex::ECMAScript);
    return std::regex_match(name, re);
}

AgyStep decode_raw(const AgyRow& row) {
    AgyStep unreadable;
    unreadable.kind = AgyStep::Kind::Unreadable;
    unreadable.idx = row.idx;
    if (row.step_format != 0) return unreadable;

    if (row.step_type == AGY_TOOL) {
        const auto call = agy_message(read_agy_wire(row.metadata), 4);
        const auto id = agy_string(call, 1);
        const auto name = agy_string(call, 2);
        if (!id || str::utf16_length(*id) > 128 || !name || !valid_tool_name(*name)) return unreadable;
        AgyStep step;
        step.kind = AgyStep::Kind::Tool;
        step.idx = row.idx;
        step.name = *name;
        step.id = *id;
        return step;
    }

    const auto payload = read_agy_wire(row.step_payload);
    if (agy_integer(payload, 1) != std::optional<std::int64_t>(row.step_type)) return unreadable;
    if (row.step_type == AGY_USER) {
        const auto input = agy_message(payload, 19);
        auto text = agy_string(input, 2);
        if (!text) text = agy_string(agy_message(input, 3), 1);
        if (!text) return unreadable;
        auto timestamp = step_timestamp(read_agy_wire(row.metadata));
        if (!timestamp) timestamp = step_timestamp(agy_message(payload, 5));
        AgyStep step;
        step.kind = AgyStep::Kind::User;
        step.idx = row.idx;
        step.text = text;
        step.timestamp = timestamp;
        return step;
    }

    const auto response = agy_message(payload, 20);
    if (!response) return unreadable;
    const auto published = agy_string(response, 8);
    AgyStep step;
    step.kind = AgyStep::Kind::Assistant;
    step.idx = row.idx;
    step.status = row.status;
    step.text = published ? published : agy_string(response, 1);
    step.published = published.has_value();
    step.has_tool_calls = response->contains(7);
    return step;
}

// src/contracts/agy-step.contract.ts
contract::Verdict step_post(const AgyStep& result, const AgyRow& row) {
    if (result.kind == AgyStep::Kind::Unreadable) return std::nullopt;
    const int expected_type = result.kind == AgyStep::Kind::User        ? 14
                              : result.kind == AgyStep::Kind::Assistant ? 15
                                                                        : 132;
    if (row.step_type != expected_type || row.step_format != 0 || row.idx != result.idx)
        return "agy step identity mismatch";
    if (result.kind == AgyStep::Kind::Tool) {
        return !result.name.empty() && !result.id.empty() ? contract::Verdict{}
                                                          : "agy tool summary contained unexpected fields";
    }
    const bool has_text = result.text && !result.text->empty();
    if (result.kind == AgyStep::Kind::Assistant && !has_text) return std::nullopt;
    return has_text ? contract::Verdict{} : "agy text frame lacked a prompt or displayed answer";
}

}  // namespace

AgyStep decode_agy_step(const AgyRow& row) {
    return contract::observe<AgyStep>(
        {"C-10", "cca51b05", "src/agy-steps.ts:41"}, {}, [&] { return decode_raw(row); },
        [&](const AgyStep& result) { return step_post(result, row); });
}

}  // namespace lictor
