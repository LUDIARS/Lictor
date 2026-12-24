// Domain: native-runtime
#pragma once
// Internal glue between cpp/src/pty.cpp (shared) and the per-OS pty_posix.cpp
// / pty_win.cpp. Not part of the public API.
#include <string_view>

namespace lictor::console::detail {

// Implemented per OS.
void start_resize_watcher();   // once; calls emit_resize() on size changes
void start_stdin_reader();     // once; calls deliver_stdin / deliver_stdin_end

// Implemented in pty.cpp. Called WITHOUT the js lock held.
void emit_resize();
void deliver_stdin(std::string_view chunk);
void deliver_stdin_end();

}  // namespace lictor::console::detail
