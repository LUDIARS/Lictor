// Domain: native-runtime
#pragma once
// Checked number conversions used by the port (AIFormat §C2.2 / §C2.6).
#include <charconv>
#include <concepts>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace lictor {

// The whole text as a decimal integer; nullopt when it is empty, has any other
// character (a leading '+' included) or does not fit T.
template <std::integral T>
std::optional<T> parse_int(std::string_view text) {
    T value{};
    const char* const end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end) return std::nullopt;
    return value;
}

// static_cast that throws when the value does not survive the conversion.
template <std::integral To, std::integral From>
To checked_narrow(From value) {
    if (!std::in_range<To>(value)) throw std::range_error("integer out of range");
    return static_cast<To>(value);
}

}  // namespace lictor
