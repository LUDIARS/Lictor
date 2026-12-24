// Domain: session-coordination
// src/session-state-authority.ts
#include "lictor/session_state_authority.hpp"

#include <algorithm>

#include "lictor/text.hpp"
#include "portus/crypto.hpp"

namespace lictor {

namespace {
constexpr const char* kStateDirArg = "--state-dir-b64";

bool is_base64url(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}
}  // namespace

std::string encode_session_state_dir_argument(const std::string& state_dir) {
    // Buffer.from(stateDir, "utf8"): the C++ string is already UTF-8 bytes
    // (re-encode so invalid sequences become U+FFFD as Node would have them).
    const std::string utf8 = encode_utf8(decode_utf8_lossy(state_dir));
    return std::string(kStateDirArg) + " " + portus::base64url_encode(utf8);
}

std::optional<std::string> decode_session_state_dir_argument(const std::vector<std::string>& args) {
    const auto it = std::find(args.begin(), args.end(), kStateDirArg);
    if (it == args.end()) return std::nullopt;
    const std::string encoded = (it + 1) != args.end() ? *(it + 1) : "";
    if (encoded.empty() || !is_base64url(encoded)) return std::nullopt;
    // Node ignores a dangling single sextet at the end.
    std::string_view view = encoded;
    if (view.size() % 4 == 1) view.remove_suffix(1);
    std::string bytes;
    if (!portus::base64_decode(view, bytes)) return std::nullopt;
    std::string decoded = encode_utf8(decode_utf8_lossy(bytes));
    if (decoded.empty()) return std::nullopt;
    return decoded;
}

}  // namespace lictor
