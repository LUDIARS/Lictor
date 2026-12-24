// Domain: native-runtime
#pragma once
// node:path semantics, so file names come out exactly as the TS side builds
// them. The functions directly in node_path are path.posix; node_path::win32
// is path.win32 (drive letters, UNC, device paths, '\\' and '/').
// node_path::native picks the one Node would use on this platform.
// A braced list does not convert to std::span in C++23, hence the overloads.
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lictor::node_path {

bool is_absolute(std::string_view p);
std::string normalize(std::string_view p);
std::string join(std::span<const std::string> parts);
inline std::string join(std::initializer_list<std::string> parts) { return join(std::span<const std::string>(parts.begin(), parts.size())); }
// path.resolve(...parts) with process.cwd() given explicitly.
std::string resolve(const std::string& cwd, std::span<const std::string> parts);
inline std::string resolve(const std::string& cwd, std::initializer_list<std::string> parts) {
    return resolve(cwd, std::span<const std::string>(parts.begin(), parts.size()));
}
std::string dirname(std::string_view p);
std::string relative(const std::string& cwd, const std::string& from, const std::string& to);
std::string basename(std::string_view p, std::string_view suffix = {});
std::string extname(std::string_view p);

// path.win32. resolve/relative take process.cwd() explicitly, and the
// per-drive cwd Node reads from process.env["=C:"] through drive_cwd
// (return "" when unset).
using DriveCwdLookup = std::function<std::string(const std::string&)>;
namespace win32 {
bool is_absolute(std::string_view p);
std::string normalize(std::string_view p);
std::string join(std::span<const std::string> parts);
inline std::string join(std::initializer_list<std::string> parts) { return join(std::span<const std::string>(parts.begin(), parts.size())); }
std::string resolve(const std::string& cwd, std::span<const std::string> parts, const DriveCwdLookup& drive_cwd = {});
inline std::string resolve(const std::string& cwd, std::initializer_list<std::string> parts,
                           const DriveCwdLookup& drive_cwd = {}) {
    return resolve(cwd, std::span<const std::string>(parts.begin(), parts.size()), drive_cwd);
}
std::string dirname(std::string_view p);
std::string relative(const std::string& cwd, const std::string& from, const std::string& to,
                     const DriveCwdLookup& drive_cwd = {});
std::string basename(std::string_view p, std::string_view suffix = {});
std::string extname(std::string_view p);
// String.prototype.toLowerCase as far as relative() needs it (exposed for tests).
std::string js_to_lower(std::string_view s);
}  // namespace win32

// node:path as Node picks it on this platform: win32 on Windows (with the
// per-drive cwd read from the real environment), posix elsewhere.
namespace native {
extern const char sep;
bool is_absolute(std::string_view p);
std::string normalize(std::string_view p);
std::string join(std::span<const std::string> parts);
inline std::string join(std::initializer_list<std::string> parts) { return join(std::span<const std::string>(parts.begin(), parts.size())); }
std::string resolve(const std::string& cwd, std::span<const std::string> parts);
inline std::string resolve(const std::string& cwd, std::initializer_list<std::string> parts) {
    return resolve(cwd, std::span<const std::string>(parts.begin(), parts.size()));
}
std::string dirname(std::string_view p);
std::string relative(const std::string& cwd, const std::string& from, const std::string& to);
std::string basename(std::string_view p, std::string_view suffix = {});
std::string extname(std::string_view p);
}  // namespace native

}  // namespace lictor::node_path
