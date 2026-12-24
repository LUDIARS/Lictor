// Domain: native-runtime
#pragma once
// The per-platform half of fsx::write_atomic (jsutil_posix.cpp / jsutil_win.cpp).
#include <string>
#include <string_view>

namespace lictor::fsx::detail {

// Creates path (it must not exist), writes data and flushes it to the disk. Throws.
void write_new_file_synced(const std::string& path, std::string_view data);
// Renames from over to in one step; to keeps its old content when this throws.
void replace_file(const std::string& from, const std::string& to);

}  // namespace lictor::fsx::detail
