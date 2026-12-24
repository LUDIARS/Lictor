// Domain: bridge-attach
#pragma once
// src/attach/attach-args.ts: `lictor attach` arguments.
#include <span>
#include <string>
#include <vector>

#include "lictor/attach/attach_policy.hpp"

namespace lictor::attach {

std::vector<std::string> build_attach_args(const AttachTarget& target);
// Throws std::runtime_error on invalid arguments (same messages as the TS).
AttachTarget parse_attach_args(std::span<const std::string> argv);

}  // namespace lictor::attach
