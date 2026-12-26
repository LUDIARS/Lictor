// Domain: registry-link
#include "lictor/link/message.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <utility>

#include "lictor/jsutil.hpp"

namespace lictor::link {

namespace {

constexpr std::size_t kLengthBytes = 4;

void put_length(std::string& out, std::size_t length) {
    for (std::size_t i = 0; i < kLengthBytes; ++i) out.push_back(static_cast<char>((length >> (8 * i)) & 0xff));
}

std::size_t get_length(const char* bytes) {
    std::size_t length = 0;
    for (std::size_t i = 0; i < kLengthBytes; ++i) length |= static_cast<std::size_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
    return length;
}

bool send_frame(Stream& to, const Json& header, const std::string& body, std::size_t max_body, Clock::time_point until) {
    const std::string head = js::stringify(header);
    if (head.size() > kMaxHeaderBytes || body.size() > max_body) return false;
    std::string bytes;
    bytes.reserve(2 * kLengthBytes + head.size() + body.size());
    put_length(bytes, head.size());
    put_length(bytes, body.size());
    bytes += head;
    bytes += body;
    return to.write(bytes, until);
}

struct Frame {
    Json header;
    std::string body;
};

std::optional<Frame> read_frame(Stream& from, std::size_t max_body, Clock::time_point until) {
    std::array<char, 2 * kLengthBytes> lengths{};
    if (!from.read(lengths.data(), lengths.size(), until)) return std::nullopt;
    const std::size_t head_size = get_length(lengths.data());
    const std::size_t body_size = get_length(lengths.data() + kLengthBytes);
    if (head_size > kMaxHeaderBytes || body_size > max_body) return std::nullopt;
    std::string head(head_size, '\0');
    Frame out;
    out.body.assign(body_size, '\0');
    if (!from.read(head.data(), head.size(), until) || !from.read(out.body.data(), out.body.size(), until)) return std::nullopt;
    auto header = js::parse(head);
    if (!header || !header->is_object()) return std::nullopt;
    out.header = std::move(*header);
    return out;
}

// A whole number from 0 to the largest int.
std::optional<int> count(const Json& header, const char* key) {
    const auto value = js::num_field(header, key);
    if (!value || !(*value >= 0) || *value > std::numeric_limits<int>::max()) return std::nullopt;
    const int whole = static_cast<int>(*value);
    return static_cast<double>(whole) == *value ? std::optional(whole) : std::nullopt;
}

}  // namespace

bool send(Stream& to, const RequestFrame& frame, Clock::time_point until) {
    const Json header = Json::object({{"registry", frame.registry},
                                      {"method", frame.method},
                                      {"path", frame.path},
                                      {"session", frame.session},
                                      {"secret", frame.secret},
                                      {"timeoutMs", std::max(frame.timeout_ms, 0)}});
    return send_frame(to, header, frame.body, kMaxRequestBytes, until);
}

bool send(Stream& to, const ReplyFrame& frame, Clock::time_point until) {
    const Json header = frame.status != 0 ? Json::object({{"status", frame.status}})
                                          : Json::object({{"status", 0}, {"maybeSent", frame.maybe_sent}, {"reason", frame.reason}});
    return send_frame(to, header, frame.status != 0 ? frame.body : std::string(), kMaxReplyBytes, until);
}

std::optional<RequestFrame> read_request(Stream& from, Clock::time_point until) {
    auto frame = read_frame(from, kMaxRequestBytes, until);
    if (!frame) return std::nullopt;
    const auto text = [&](const char* key) -> std::optional<std::string> {
        const Json* value = frame->header.find(key);
        return value && value->is_string() ? std::optional(value->as_string()) : std::nullopt;
    };
    auto registry = text("registry");
    auto method = text("method");
    auto path = text("path");
    auto session = text("session");
    auto secret = text("secret");
    const auto timeout = count(frame->header, "timeoutMs");
    if (!registry || !method || !path || !session || !secret || !timeout) return std::nullopt;
    return RequestFrame{std::move(*registry), std::move(*method), std::move(*path), std::move(*session), std::move(*secret), std::move(frame->body), *timeout};
}

std::optional<ReplyFrame> read_reply(Stream& from, Clock::time_point until) {
    auto frame = read_frame(from, kMaxReplyBytes, until);
    if (!frame) return std::nullopt;
    const auto status = count(frame->header, "status");
    if (!status) return std::nullopt;
    if (*status != 0) return ReplyFrame{.status = *status, .body = std::move(frame->body), .reason = {}};
    const auto maybe_sent = js::bool_field(frame->header, "maybeSent");
    if (!maybe_sent) return std::nullopt;
    return ReplyFrame{.body = {}, .maybe_sent = *maybe_sent, .reason = js::str_field(frame->header, "reason").value_or("")};
}

}  // namespace lictor::link
