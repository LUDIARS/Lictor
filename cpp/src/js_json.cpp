// Domain: native-runtime
#include "lictor/js_json.hpp"

#include <charconv>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "lictor/numeric.hpp"

namespace lictor {

using portus::Json;

std::string js_number_to_string(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v < 0 ? "-Infinity" : "Infinity";
    if (v == 0) return "0";  // also -0
    std::string sign = v < 0 ? "-" : "";
    const double a = std::fabs(v);
    // Shortest round-trip digits, then lay them out per ECMA-262 Number::toString.
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof buf, a, std::chars_format::scientific);
    std::string sci(buf, res.ptr);
    const auto epos = sci.find('e');
    std::string digits;
    for (char c : sci.substr(0, epos)) {
        if (c != '.') digits.push_back(c);
    }
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    // to_chars writes "e+05" / "e-05"; from_chars takes the '-' but not the '+'.
    const auto exponent = parse_int<int>(std::string_view(sci).substr(epos + (sci[epos + 1] == '+' ? 2 : 1)));
    if (!exponent) throw std::logic_error("unexpected exponent: " + sci);
    const int e = *exponent;
    const int k = checked_narrow<int>(digits.size());
    const int n = e + 1;  // decimal point position
    std::string out;
    if (k <= n && n <= 21) {
        out = digits + std::string(static_cast<std::size_t>(n - k), '0');
    } else if (0 < n && n <= 21) {
        out = digits.substr(0, static_cast<std::size_t>(n)) + "." + digits.substr(static_cast<std::size_t>(n));
    } else if (-6 < n && n <= 0) {
        out = "0." + std::string(static_cast<std::size_t>(-n), '0') + digits;
    } else {
        const int exp = n - 1;
        const std::string es = (exp >= 0 ? "+" : "-") + std::to_string(exp >= 0 ? exp : -exp);
        out = k == 1 ? digits + "e" + es : digits.substr(0, 1) + "." + digits.substr(1) + "e" + es;
    }
    return sign + out;
}

std::string js_quote(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    out += b;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out + "\"";
}

namespace {

// Array-index keys ("0".."4294967294", canonical form) come first in
// ascending order in a JS object, whatever order they were inserted in.
bool array_index(const std::string& k, std::uint64_t& out) {
    if (k.empty() || k.size() > 10 || (k.size() > 1 && k[0] == '0')) return false;
    std::uint64_t v = 0;
    for (char c : k) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    if (v >= 4294967295ULL) return false;
    out = v;
    return true;
}

std::vector<const Json::Member*> js_key_order(const Json::Object& members) {
    std::vector<std::pair<std::uint64_t, const Json::Member*>> indexed;
    std::vector<const Json::Member*> named;
    for (const auto& m : members) {
        std::uint64_t idx = 0;
        if (array_index(m.first, idx)) indexed.emplace_back(idx, &m);
        else named.push_back(&m);
    }
    std::stable_sort(indexed.begin(), indexed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const Json::Member*> out;
    for (const auto& [idx, m] : indexed) out.push_back(m);
    out.insert(out.end(), named.begin(), named.end());
    return out;
}

void write(const Json& j, int indent, int depth, std::string& out) {
    const std::string nl = indent > 0 ? "\n" : "";
    auto pad = [&](int d) { return std::string(static_cast<std::size_t>(indent * d), ' '); };
    if (j.is_null()) out += "null";
    else if (j.is_bool()) out += j.as_bool() ? "true" : "false";
    else if (j.is_number()) out += std::isfinite(j.as_number()) ? js_number_to_string(j.as_number()) : "null";
    else if (j.is_string()) out += js_quote(j.as_string());
    else if (j.is_array()) {
        if (j.items().empty()) { out += "[]"; return; }
        out += "[" + nl;
        bool first = true;
        for (const Json& item : j.items()) {
            if (!first) out += "," + nl;
            first = false;
            out += pad(depth + 1);
            write(item, indent, depth + 1, out);
        }
        out += nl + pad(depth) + "]";
    } else {
        if (j.members().empty()) { out += "{}"; return; }
        out += "{" + nl;
        bool first = true;
        for (const Json::Member* m : js_key_order(j.members())) {
            const auto& [key, value] = *m;
            if (!first) out += "," + nl;
            first = false;
            out += pad(depth + 1) + js_quote(key) + (indent > 0 ? ": " : ":");
            write(value, indent, depth + 1, out);
        }
        out += nl + pad(depth) + "}";
    }
}

}  // namespace

std::string js_stringify(const Json& value, int indent) {
    std::string out;
    write(value, indent, 0, out);
    return out;
}

}  // namespace lictor
