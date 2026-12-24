// Domain: session-artifact-relay
#pragma once
// src/send-file-relay.ts: relaying SendUserFile to Discord (pure logic).
// extract_send_file_relay returns the JSON body the hook posts;
// parse_send_file_relay is the typed form of it.
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

inline constexpr std::size_t kMaxRelayFiles = 10;

struct SendFileRelayInput {
    std::vector<std::string> files;
    std::optional<std::string> caption;
};

// extractSendFileRelay: {files, caption?} (nullopt: do not relay).
std::optional<Json> extract_send_file_relay(const Json& input);
// The same as a struct (nullopt: do not relay).
std::optional<SendFileRelayInput> parse_send_file_relay(const Json& input);
std::string build_send_file_text(const SendFileRelayInput& relay);
std::string build_send_file_fallback_text(const SendFileRelayInput& relay, const std::string& reason);
// describeSendFileRelayFailure: pass the Error's message ("" when the thrown value was not an Error).
std::string describe_send_file_relay_failure(std::string_view error_message);

}  // namespace lictor
