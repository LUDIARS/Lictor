// Domain: native-runtime
#include "lictor/jsutil.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include "lictor/js_json.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"
#include "portus/id.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace lictor {

namespace fs = std::filesystem;
using platform::from_fs_path;
using platform::to_fs_path;

namespace fsx {

std::optional<std::string> read_bytes(const std::string& path) {
    std::ifstream f(to_fs_path(path), std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss;
    ss << f.rdbuf();
    if (f.bad()) return std::nullopt;
    return ss.str();
}

std::optional<std::string> read_text(const std::string& path) {
    auto b = read_bytes(path);
    if (!b) return std::nullopt;
    return encode_utf8(decode_utf8_lossy(*b));
}

void write_text(const std::string& path, std::string_view data) {
    std::ofstream f(to_fs_path(path), std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("ENOENT: cannot open " + path);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!f) throw std::runtime_error("write failed: " + path);
}

void append_text(const std::string& path, std::string_view data) {
    std::ofstream f(to_fs_path(path), std::ios::binary | std::ios::app);
    if (!f) throw std::runtime_error("ENOENT: cannot open " + path);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!f) throw std::runtime_error("append failed: " + path);
}

void write_atomic(const std::string& path, std::string_view data) {
    const std::string tmp = path + ".tmp-" + std::to_string(
#ifdef _WIN32
        static_cast<long>(::GetCurrentProcessId())
#else
        static_cast<long>(::getpid())
#endif
    ) + "-" + str::uuid().substr(0, 8);
    write_text(tmp, data);
    std::error_code ec;
    fs::rename(to_fs_path(tmp), to_fs_path(path), ec);
    if (ec) {
        fs::remove(to_fs_path(tmp), ec);
        throw std::runtime_error("rename failed: " + path);
    }
}

void mkdirp(const std::string& path) {
    std::error_code ec;
    fs::create_directories(to_fs_path(path), ec);
    if (ec && !fs::is_directory(to_fs_path(path))) throw std::runtime_error("mkdir failed: " + path + ": " + ec.message());
}

bool exists(const std::string& path) {
    std::error_code ec;
    return fs::exists(to_fs_path(path), ec);
}

bool is_dir(const std::string& path) {
    std::error_code ec;
    return fs::is_directory(to_fs_path(path), ec);
}

bool is_file(const std::string& path) {
    std::error_code ec;
    return fs::is_regular_file(to_fs_path(path), ec);
}

std::vector<std::string> list_dir(const std::string& path) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(to_fs_path(path), ec), end; !ec && it != end; it.increment(ec))
        out.push_back(from_fs_path(it->path().filename()));
    return out;
}

void remove_all(const std::string& path) {
    std::error_code ec;
    fs::remove_all(to_fs_path(path), ec);
}

bool remove_file(const std::string& path) {
    std::error_code ec;
    return fs::remove(to_fs_path(path), ec) && !ec;
}

void rename(const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(to_fs_path(from), to_fs_path(to), ec);
    if (ec) throw std::runtime_error("rename failed: " + from + " -> " + to + ": " + ec.message());
}

std::optional<std::int64_t> mtime_ms(const std::string& path) {
    std::error_code ec;
    const auto t = fs::last_write_time(to_fs_path(path), ec);
    if (ec) return std::nullopt;
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    return std::chrono::duration_cast<std::chrono::milliseconds>(sys.time_since_epoch()).count();
}

std::optional<std::uint64_t> file_size(const std::string& path) {
    std::error_code ec;
    const auto n = fs::file_size(to_fs_path(path), ec);
    if (ec) return std::nullopt;
    return n;
}

std::optional<std::string> real_path(const std::string& path) {
    std::error_code ec;
    const auto r = fs::canonical(to_fs_path(path), ec);
    if (ec) return std::nullopt;
    return from_fs_path(r);
}

std::string tmp_dir() {
#ifdef _WIN32
    for (const char* k : {"TEMP", "TMP"})
        if (auto v = platform::getenv_utf8(k); v && !v->empty()) {
            std::string p = *v;
            while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) p.pop_back();
            return p;
        }
    return platform::getenv_utf8("SystemRoot").value_or("C:\\Windows") + "\\temp";
#else
    for (const char* k : {"TMPDIR", "TMP", "TEMP"})
        if (auto v = platform::getenv_utf8(k); v && !v->empty()) {
            std::string p = *v;
            while (p.size() > 1 && p.back() == '/') p.pop_back();
            return p;
        }
    return "/tmp";
#endif
}

std::string hostname() {
#ifdef _WIN32
    wchar_t buf[256];
    DWORD n = 256;
    if (::GetComputerNameExW(ComputerNameDnsHostname, buf, &n)) {
        return from_fs_path(fs::path(std::wstring(buf, n)));
    }
    return "localhost";
#else
    char buf[256] = {};
    if (::gethostname(buf, sizeof buf - 1) == 0) return buf;
    return "localhost";
#endif
}

}  // namespace fsx

namespace str {

std::string trim(std::string_view s) { return js_trim_utf8(s); }
bool starts_with(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool ends_with(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

std::vector<std::string> split(std::string_view s, std::string_view sep) {
    std::vector<std::string> out;
    if (sep.empty()) {
        for (char c : s) out.emplace_back(1, c);
        return out;
    }
    std::size_t start = 0;
    for (;;) {
        const auto k = s.find(sep, start);
        if (k == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            return out;
        }
        out.emplace_back(s.substr(start, k - start));
        start = k + sep.size();
    }
}

std::string join(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string replace_all(std::string_view s, std::string_view from, std::string_view to) {
    if (from.empty()) return std::string(s);
    std::string out;
    std::size_t start = 0;
    for (;;) {
        const auto k = s.find(from, start);
        if (k == std::string_view::npos) break;
        out.append(s.substr(start, k - start));
        out.append(to);
        start = k + from.size();
    }
    out.append(s.substr(start));
    return out;
}

std::size_t utf16_length(std::string_view s) {
    std::size_t n = 0;
    for (char32_t c : decode_utf8_lossy(s)) n += c >= 0x10000 ? 2 : 1;
    return n;
}

std::string slice_units(std::string_view s, std::size_t n) {
    std::u32string out;
    std::size_t units = 0;
    for (char32_t c : decode_utf8_lossy(s)) {
        const std::size_t w = c >= 0x10000 ? 2 : 1;
        if (units + w > n) {
            if (units < n) out.push_back(0xFFFD);  // the lone high surrogate JS would keep
            break;
        }
        out.push_back(c);
        units += w;
    }
    return encode_utf8(out);
}

std::string encode_uri_component(std::string_view s) {
    static const char* hexd = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                          c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')';
        if (keep) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hexd[c >> 4]);
            out.push_back(hexd[c & 15]);
        }
    }
    return out;
}

std::string form_encode(std::string_view s) {
    static const char* hexd = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                          c == '_' || c == '.' || c == '*';
        if (keep) out.push_back(static_cast<char>(c));
        else if (c == ' ') out.push_back('+');
        else {
            out.push_back('%');
            out.push_back(hexd[c >> 4]);
            out.push_back(hexd[c & 15]);
        }
    }
    return out;
}

std::optional<double> to_number(std::string_view s) {
    const std::string t = trim(s);
    if (t.empty()) return 0.0;
    if (t == "Infinity" || t == "+Infinity") return INFINITY;
    if (t == "-Infinity") return -INFINITY;
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X' || t[1] == 'o' || t[1] == 'O' || t[1] == 'b' || t[1] == 'B')) {
        const int base = (t[1] == 'x' || t[1] == 'X') ? 16 : (t[1] == 'o' || t[1] == 'O') ? 8 : 2;
        double v = 0;
        for (std::size_t i = 2; i < t.size(); ++i) {
            const char c = t[i];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
            if (d >= base) return std::nullopt;
            v = v * base + d;
        }
        return v;
    }
    // StrDecimalLiteral: [+-] digits [. digits] [e [+-] digits]
    std::size_t i = 0;
    if (t[i] == '+' || t[i] == '-') ++i;
    bool digits = false;
    while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i, digits = true;
    if (i < t.size() && t[i] == '.') {
        ++i;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i, digits = true;
    }
    if (!digits) return std::nullopt;
    if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
        ++i;
        if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
        bool ed = false;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i, ed = true;
        if (!ed) return std::nullopt;
    }
    if (i != t.size()) return std::nullopt;
    return std::strtod(t.c_str(), nullptr);
}

std::string num(double n) { return js_number_to_string(n); }

std::string uuid() { return portus::uuidv4(); }

}  // namespace str

namespace js {

std::optional<Json> parse(std::string_view text) {
    try {
        return Json::parse(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::string stringify(const Json& v, int indent) { return js_stringify(v, indent); }

std::optional<std::string> str_field(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    if (!v || !v->is_string() || v->as_string().empty()) return std::nullopt;
    return v->as_string();
}

std::optional<double> num_field(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    if (!v || !v->is_number() || !std::isfinite(v->as_number())) return std::nullopt;
    return v->as_number();
}

std::optional<bool> bool_field(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    if (!v || !v->is_bool()) return std::nullopt;
    return v->as_bool();
}

const Json* obj_field(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    return v && v->is_object() ? v : nullptr;
}

const Json* arr_field(const Json& obj, std::string_view key) {
    const Json* v = obj.find(key);
    return v && v->is_array() ? v : nullptr;
}

bool truthy(const Json& v) {
    if (v.is_null()) return false;
    if (v.is_bool()) return v.as_bool();
    if (v.is_number()) return v.as_number() != 0 && !std::isnan(v.as_number());
    if (v.is_string()) return !v.as_string().empty();
    return true;
}

std::string to_string(const Json& v) {
    if (v.is_null()) return "null";
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_number()) return str::num(v.as_number());
    if (v.is_string()) return v.as_string();
    if (v.is_array()) {
        std::string out;
        bool first = true;
        for (const auto& e : v.items()) {
            if (!first) out += ',';
            first = false;
            if (!e.is_null()) out += to_string(e);
        }
        return out;
    }
    return "[object Object]";
}

}  // namespace js

}  // namespace lictor
