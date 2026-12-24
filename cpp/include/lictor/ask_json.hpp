// Domain: ask-marker-relay
#pragma once
// src/ask-json.ts — ask marker (```ask + JSON) extraction and lenient parse.
// Pure functions on UTF-8 text.
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

// The balanced {...} after the first ```ask fence; nullopt when there is no
// fence, no opening brace, or the braces never close.
std::optional<std::string> extract_ask_json_text(const std::string& text);
// text without its first ```ask ... ``` block (see the TS doc comment).
std::string strip_ask_block(const std::string& text);
// Best-effort syntactic repair of hand-written JSON.
std::string repair_json(const std::string& raw);
// JSON.parse, then JSON.parse(repairJson(raw)); nullopt when both fail.
// (A parsed JSON null comes back as a Json null, not nullopt.)
std::optional<Json> parse_lenient_json(const std::string& raw);

}  // namespace lictor
