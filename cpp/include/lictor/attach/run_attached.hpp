// Domain: bridge-attach
#pragma once
// src/attach/run-attached.ts: `lictor attach` — the headless resident process for a bridge session.
#include <span>
#include <string>
#include <vector>

namespace lictor::attach {

inline constexpr const char* kAttachMode = "attach";

// Returns only when not attaching; once attached the process exits on detach.
int run_attached(std::span<const std::string> argv);

}  // namespace lictor::attach
