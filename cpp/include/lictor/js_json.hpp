// Domain: native-runtime
#pragma once
// JSON.stringify-compatible output for portus::Json. Portus' dump() is valid
// JSON but not byte-identical (\b \f, DEL, %.17g numbers). Hook stdout and
// files that the TS side also writes must match byte for byte.
#include <string>

#include "portus/json.hpp"

namespace lictor {

std::string js_number_to_string(double value);           // Number.prototype.toString()
std::string js_quote(std::string_view utf8);              // JSON.stringify(string)
std::string js_stringify(const portus::Json& value, int indent = 0);

}  // namespace lictor
