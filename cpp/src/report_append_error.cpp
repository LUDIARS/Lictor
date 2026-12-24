// Domain: session-coordination
#include "lictor/report_append_error.hpp"

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

namespace {
bool is_missing_raw(int status, const std::string& text) {
    if (status != 404) return false;
    const auto body = js::parse(text);
    if (!body || !(body->is_object() || body->is_array())) return false;
    const Json* e = body->find("error");
    return e && e->is_string() && e->as_string() == "report_not_found";
}
}  // namespace

bool is_missing_report_response(int status, const std::string& text) {
    // Fixed reason only: upstream response text must never enter contract logs.
    return contract::observe<bool>(
        {"C-1", "a7c73687", "src/report-append-error.ts:9"}, {}, [&] { return is_missing_raw(status, text); },
        [&](const bool& result) -> contract::Verdict {
            const auto body = js::parse(text);
            const Json* code = status == 404 && body && body->is_object() ? body->find("error") : nullptr;
            const bool expected = code && *code == Json("report_not_found");
            return result == expected ? contract::Verdict{} : "report response classification mismatch";
        });
}

}  // namespace lictor
