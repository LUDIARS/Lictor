// Domain: native-runtime
#include "lictor/js_date.hpp"

#include <cmath>
#include <ctime>
#include <string>

namespace lictor {

namespace {

long long days_from_civil(long long y, long long m, long long d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool digits(std::string_view s, std::size_t& i, std::size_t n, long long& out) {
    if (i + n > s.size()) return false;
    long long v = 0;
    for (std::size_t k = 0; k < n; ++k) {
        const char c = s[i + k];
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    i += n;
    return true;
}

// Offset of local time from UTC (ms) for the given UTC-ish wall clock, as V8 does
// for date-time strings without an offset.
std::optional<double> local_to_utc(long long y, long long mo, long long d, long long h, long long mi, long long s,
                                   long long ms) {
    std::tm tm{};
    tm.tm_year = static_cast<int>(y - 1900);
    tm.tm_mon = static_cast<int>(mo - 1);
    tm.tm_mday = static_cast<int>(d);
    tm.tm_hour = static_cast<int>(h);
    tm.tm_min = static_cast<int>(mi);
    tm.tm_sec = static_cast<int>(s);
    tm.tm_isdst = -1;
    const std::time_t t = std::mktime(&tm);
    if (t == static_cast<std::time_t>(-1)) return std::nullopt;
    return static_cast<double>(t) * 1000.0 + static_cast<double>(ms);
}

}  // namespace

std::optional<double> js_date_parse(std::string_view s) {
    std::size_t i = 0;
    long long year = 0;
    if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
        const bool neg = s[0] == '-';
        ++i;
        if (!digits(s, i, 6, year)) return std::nullopt;
        if (neg && year == 0) return std::nullopt;
        if (neg) year = -year;
    } else if (!digits(s, i, 4, year)) {
        return std::nullopt;
    }
    long long month = 1, day = 1;
    if (i < s.size() && s[i] == '-') {
        ++i;
        if (!digits(s, i, 2, month)) return std::nullopt;
        if (i < s.size() && s[i] == '-') {
            ++i;
            if (!digits(s, i, 2, day)) return std::nullopt;
        }
    }
    if (month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;
    long long hour = 0, minute = 0, second = 0, millis = 0;
    bool has_time = false;
    bool has_offset = false;
    long long offset_min = 0;
    if (i < s.size() && (s[i] == 'T' || s[i] == 't' || s[i] == ' ')) {
        ++i;
        has_time = true;
        if (!digits(s, i, 2, hour)) return std::nullopt;
        if (i >= s.size() || s[i] != ':') return std::nullopt;
        ++i;
        if (!digits(s, i, 2, minute)) return std::nullopt;
        if (i < s.size() && s[i] == ':') {
            ++i;
            if (!digits(s, i, 2, second)) return std::nullopt;
            if (i < s.size() && (s[i] == '.' || s[i] == ',')) {
                ++i;
                std::size_t n = 0;
                long long frac = 0;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    if (n < 3) frac = frac * 10 + (s[i] - '0');
                    ++n;
                    ++i;
                }
                if (n == 0) return std::nullopt;
                for (std::size_t k = n; k < 3; ++k) frac *= 10;
                millis = frac;
            }
        }
        if (hour > 24 || minute > 59 || second > 59) return std::nullopt;
        if (hour == 24 && (minute || second || millis)) return std::nullopt;
        if (i < s.size() && (s[i] == 'Z' || s[i] == 'z')) {
            ++i;
            has_offset = true;
        } else if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            const int sign = s[i] == '-' ? -1 : 1;
            ++i;
            long long oh = 0, om = 0;
            if (!digits(s, i, 2, oh)) return std::nullopt;
            if (i < s.size() && s[i] == ':') ++i;
            if (!digits(s, i, 2, om)) return std::nullopt;
            if (oh > 23 || om > 59) return std::nullopt;
            has_offset = true;
            offset_min = sign * (oh * 60 + om);
        }
    }
    if (i != s.size()) return std::nullopt;
    if (has_time && !has_offset) return local_to_utc(year, month, day, hour, minute, second, millis);
    const long long days = days_from_civil(year, month, 1) + (day - 1);
    const double ms = static_cast<double>(days) * 86400000.0 +
                      static_cast<double>(((hour * 60 + minute) * 60 + second) * 1000 + millis) -
                      static_cast<double>(offset_min) * 60000.0;
    if (std::fabs(ms) > 8.64e15) return std::nullopt;
    return ms;
}

}  // namespace lictor
