// Domain: transcript-observation
#pragma once
// src/osc.ts: OSC 0 title on Lictor's own stdout (the terminal). Every write to
// the host terminal goes through stdout_terminal() so an OSC sequence is never
// split by pty output from another thread.
#include <string>
#include <string_view>

#include "lictor/terminal.hpp"

namespace lictor::osc {

Terminal& stdout_terminal();
std::string sanitize_title(std::string_view text);
void set_title(std::string_view text);
void reset_title();

}  // namespace lictor::osc
