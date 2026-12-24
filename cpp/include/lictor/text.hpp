// Domain: native-runtime
#pragma once
// Sanitizers ported from the TypeScript trust boundaries:
//   src/osc.ts        sanitizeTitle
//   src/sidecar.ts    sanitizeRenameArg / sanitizeKeySeq / sanitizeSlashCmd
// Inputs are bytes off the wire. They are decoded the way Node decodes a
// Buffer with toString("utf8") (invalid sequences become U+FFFD), and lengths
// are counted in UTF-16 code units like String.prototype.slice.
#include <optional>
#include <string>
#include <string_view>

namespace lictor {

inline constexpr std::size_t kMaxTitleUnits = 200;
inline constexpr std::size_t kMaxRenameUnits = 200;

// Node's Buffer.toString("utf8"): maximal-subpart U+FFFD replacement.
std::u32string decode_utf8_lossy(std::string_view bytes);
std::string encode_utf8(std::u32string_view text);

// String.prototype.trim on UTF-8 text.
std::string js_trim_utf8(std::string_view text);

std::string sanitize_title(std::string_view text);
std::string sanitize_rename_arg(std::string_view text);
std::string sanitize_key_seq(std::string_view text);
std::optional<std::string> sanitize_slash_cmd(std::string_view cmd);

}  // namespace lictor
