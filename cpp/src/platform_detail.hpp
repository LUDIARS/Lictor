// Domain: native-runtime
#pragma once
// The per-platform half of platform.cpp (platform_posix.cpp / platform_win.cpp).
#include <cstddef>

namespace lictor::platform::detail {

// Bytes read from stdin; 0 at the end, negative on error.
long read_stdin_chunk(char* buf, std::size_t size);

}  // namespace lictor::platform::detail
