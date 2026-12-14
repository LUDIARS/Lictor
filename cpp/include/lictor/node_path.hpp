#pragma once
// node:path semantics, so file names come out exactly as the TS side builds
// them. Only the POSIX flavour is implemented; Windows needs path.win32
// (drive letters, UNC, '\\') before the hooks can ship there (plan Phase 0).
#include <string>
#include <string_view>
#include <vector>

namespace lictor::node_path {

bool is_absolute(std::string_view p);
std::string normalize(std::string_view p);
std::string join(const std::vector<std::string>& parts);
// path.resolve(...parts) with process.cwd() given explicitly.
std::string resolve(const std::string& cwd, const std::vector<std::string>& parts);
std::string dirname(std::string_view p);
std::string relative(const std::string& cwd, const std::string& from, const std::string& to);

}  // namespace lictor::node_path
