// Domain: native-runtime
#pragma once
// Date.parse / new Date(s).getTime() for the ECMAScript date-time string format
// (YYYY[-MM[-DD]][THH:mm[:ss[.sss]]][Z|±HH:mm], ±YYYYYY years). Date-only forms
// are UTC, date-time forms without an offset are local time, as in V8.
// nullopt = NaN. V8's legacy (non-ISO) fallback formats are not recognised.
// Helper for the port (no TS counterpart); used by provider / codex-resume-binding.
#include <optional>
#include <string_view>

namespace lictor {

std::optional<double> js_date_parse(std::string_view s);

}  // namespace lictor
