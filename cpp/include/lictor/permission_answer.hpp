// Domain: permission-governance
#pragma once
// src/permission-answer.ts
#include <optional>
#include <string>

#include "lictor/jsutil.hpp"

namespace lictor {

// "allow" | "deny"; nullopt for anything else ("ask" included).
std::optional<std::string> to_permission_answer(const Json& decision);
// allow -> "\r", deny -> ESC.
std::string build_permission_answer_sequence(const std::string& answer);

}  // namespace lictor
