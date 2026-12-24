// Domain: context-injection
#pragma once
// src/inject-origin.ts: classify an inject's Concordia `source`.
#include <optional>
#include <string>

namespace lictor {

enum class InjectClass { Human, Lifecycle, Automatic };
InjectClass classify_inject(const std::optional<std::string>& source);
bool bypasses_marker_hold(const std::optional<std::string>& source);

}  // namespace lictor
