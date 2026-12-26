// Domain: registry-link
#pragma once
// What a Lictor and the link say to each other (spec/interface/registry-link.md). One connection
// carries one request:
//   Lictor: the version byte      link: the welcome byte, or nothing when it does not serve the caller
//   Lictor: a request frame       link: a reply frame
// A frame is two lengths (32 bits, little endian), a JSON header and a body.
#include <cstddef>
#include <optional>
#include <string>

#include "lictor/link/pipe.hpp"

namespace lictor::link {

inline constexpr char kVersionByte = 1;
inline constexpr char kWelcome = 1;
inline constexpr char kFull = 2;  // too many requests at once; nothing was done

inline constexpr std::size_t kMaxHeaderBytes = std::size_t{16} * 1024;
inline constexpr std::size_t kMaxRequestBytes = std::size_t{1024} * 1024;
inline constexpr std::size_t kMaxReplyBytes = std::size_t{8} * 1024 * 1024;

struct RequestFrame {
    std::string registry;  // the service that the caller means; the link serves one
    std::string method;
    std::string path;
    std::string session;
    std::string secret;  // of the session: never logged
    std::string body;
    int timeout_ms = 0;
};

struct ReplyFrame {
    int status = 0;  // 0: no answer from the registry
    std::string body;
    // With status 0 only:
    bool maybe_sent = false;
    std::string reason;
};

bool send(Stream& to, const RequestFrame& frame, Clock::time_point until);
bool send(Stream& to, const ReplyFrame& frame, Clock::time_point until);
// nullopt: closed, late, or not a frame of this version.
std::optional<RequestFrame> read_request(Stream& from, Clock::time_point until);
std::optional<ReplyFrame> read_reply(Stream& from, Clock::time_point until);

}  // namespace lictor::link
