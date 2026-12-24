// Domain: context-injection
// src/fs-rpc.ts
#include "lictor/fs_rpc.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <regex>
#include <set>
#include <system_error>
#include <vector>

#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

namespace fs = std::filesystem;
namespace np = node_path::native;

constexpr std::size_t kMaxReadBytes = 256 * 1024;
constexpr std::size_t kMaxListEntries = 1000;
constexpr std::size_t kMaxGrepMatches = 100;
constexpr std::size_t kMaxGrepFiles = 5000;
// std::regex recurses once per matched character, so a long line (a minified file) overflows the stack.
constexpr std::size_t kMaxGrepLineBytes = 4000;
const std::set<std::string> kSkipDirs = {".git", "node_modules", "dist", "build", ".next", ".turbo", "target"};

Json error_json(std::string message) { return Json::object({{"error", std::move(message)}}); }

// libuv's code / message for an errno value, as Node formats fs errors:
// "<CODE>: <message>, <syscall> '<path>'".
std::string node_fs_message(int err, const std::string& syscall, const std::optional<std::string>& path) {
    std::string code;
    std::string text;
    switch (err) {
        case ENOENT: code = "ENOENT"; text = "no such file or directory"; break;
        case EACCES: code = "EACCES"; text = "permission denied"; break;
        case EPERM: code = "EPERM"; text = "operation not permitted"; break;
        case ENOTDIR: code = "ENOTDIR"; text = "not a directory"; break;
        case EISDIR: code = "EISDIR"; text = "illegal operation on a directory"; break;
        case ELOOP: code = "ELOOP"; text = "too many symbolic links encountered"; break;
        case ENAMETOOLONG: code = "ENAMETOOLONG"; text = "name too long"; break;
        case EMFILE: code = "EMFILE"; text = "too many open files"; break;
        case EBUSY: code = "EBUSY"; text = "resource busy or locked"; break;
        case EINVAL: code = "EINVAL"; text = "invalid argument"; break;
        case EIO: code = "EIO"; text = "i/o error"; break;
        default: code = "UNKNOWN"; text = "unknown error"; break;
    }
    std::string out = code + ": " + text + ", " + syscall;
    if (path) out += " '" + *path + "'";
    return out;
}

int errno_of(const std::error_code& ec) {
    const auto cond = ec.default_error_condition();
    if (cond.category() == std::generic_category()) return cond.value();
#ifdef _WIN32
    switch (ec.value()) {
        case 2: case 3: return ENOENT;   // ERROR_FILE_NOT_FOUND / ERROR_PATH_NOT_FOUND
        case 5: return EPERM;            // ERROR_ACCESS_DENIED (libuv maps it to EPERM)
        case 267: return ENOTDIR;        // ERROR_DIRECTORY
        case 32: return EBUSY;           // ERROR_SHARING_VIOLATION
        default: break;
    }
#endif
    return -1;
}

bool is_dir_path(const std::string& p) {
    std::error_code ec;
    return fs::is_directory(platform::to_fs_path(p), ec);
}

// readFileSync(p): the bytes, or Node's error message.
std::expected<std::string, std::string> read_file(const std::string& p) {
#ifdef _WIN32
    std::FILE* f = nullptr;
    const errno_t open_err = _wfopen_s(&f, platform::to_fs_path(p).c_str(), L"rb");
    if (!f) return std::unexpected(node_fs_message(open_err, "open", p));
#else
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return std::unexpected(node_fs_message(errno, "open", p));
#endif
    if (is_dir_path(p)) {
        std::fclose(f);
        return std::unexpected(node_fs_message(EISDIR, "read", std::nullopt));
    }
    std::string out;
    char buf[65536];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n > 0) out.append(buf, n);
        if (n < sizeof buf) {
            if (std::ferror(f)) {
                const int e = errno;
                std::fclose(f);
                return std::unexpected(node_fs_message(e ? e : EIO, "read", std::nullopt));
            }
            break;
        }
    }
    std::fclose(f);
    return out;
}

struct Dirent {
    std::string name;
    bool is_file = false;
    bool is_dir = false;
};

// readdirSync(p, { withFileTypes: true }) in directory order.
std::expected<std::vector<Dirent>, std::string> read_dir(const std::string& p) {
    std::vector<Dirent> out;
    std::error_code ec;
    fs::directory_iterator it(platform::to_fs_path(p), ec);
    if (ec) return std::unexpected(node_fs_message(errno_of(ec), "scandir", p));
    for (fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        Dirent d;
        d.name = platform::from_fs_path(it->path().filename());
        std::error_code sec;
        const auto st = it->symlink_status(sec);  // Dirent types do not follow links
        if (!sec) {
            d.is_file = fs::is_regular_file(st);
            d.is_dir = fs::is_directory(st);
        }
        out.push_back(std::move(d));
    }
    if (ec) return std::unexpected(node_fs_message(errno_of(ec), "scandir", p));
    return out;
}

std::optional<std::uint64_t> stat_size(const std::string& p) {
    std::error_code ec;
    const auto n = fs::file_size(platform::to_fs_path(p), ec);
    if (ec) return std::nullopt;
    return n;
}

// String.prototype.localeCompare approximation of ICU's root collation for
// the names file explorers show: punctuation < digits < letters, letters
// compared case-insensitively first, lower case before upper case on a tie,
// then code point order.
int collation_class(char32_t c) {
    if (c < 0x80) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return 3;
        if (c >= '0' && c <= '9') return 2;
        return 1;
    }
    return 4;
}
char32_t fold(char32_t c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

int locale_compare(const std::string& a, const std::string& b) {
    const std::u32string x = decode_utf8_lossy(a);
    const std::u32string y = decode_utf8_lossy(b);
    const std::size_t n = std::min(x.size(), y.size());
    for (std::size_t i = 0; i < n; ++i) {  // primary
        const int cx = collation_class(x[i]);
        const int cy = collation_class(y[i]);
        if (cx != cy) return cx < cy ? -1 : 1;
        const char32_t fx = fold(x[i]);
        const char32_t fy = fold(y[i]);
        if (fx != fy) return fx < fy ? -1 : 1;
    }
    if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
    for (std::size_t i = 0; i < n; ++i) {  // tertiary: lower before upper
        if (x[i] != y[i]) {
            const bool lx = x[i] >= 'a' && x[i] <= 'z';
            return lx ? -1 : 1;
        }
    }
    return 0;
}

std::string to_utf8_text(std::string_view bytes) { return encode_utf8(decode_utf8_lossy(bytes)); }

struct DeadlineExceeded {};

// Throws DeadlineExceeded once its time is up.
class Deadline {
public:
    explicit Deadline(int ms) : end_(std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)) {}
    void check() const {
        if (std::chrono::steady_clock::now() >= end_) throw DeadlineExceeded{};
    }
    // Looks at the clock on every 4096th call.
    void tick() {
        if ((++ticks_ & 0xfff) == 0) check();
    }

private:
    std::chrono::steady_clock::time_point end_;
    unsigned ticks_ = 0;
};

// Lets a deadline stop std::regex: it moves its iterators all the time while it backtracks.
class TimedIterator {
public:
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = char;
    using difference_type = std::ptrdiff_t;
    using pointer = const char*;
    using reference = const char&;

    TimedIterator() = default;
    TimedIterator(const char* at, Deadline& deadline) : at_(at), deadline_(&deadline) {}
    reference operator*() const { return *at_; }
    TimedIterator& operator++() {
        deadline_->tick();
        ++at_;
        return *this;
    }
    TimedIterator operator++(int) {
        TimedIterator before = *this;
        ++*this;
        return before;
    }
    TimedIterator& operator--() {
        --at_;
        return *this;
    }
    TimedIterator operator--(int) {
        TimedIterator before = *this;
        --*this;
        return before;
    }
    bool operator==(const TimedIterator& other) const { return at_ == other.at_; }

private:
    const char* at_ = nullptr;
    Deadline* deadline_ = nullptr;
};

bool line_matches(std::string_view line, const std::regex& re, Deadline& deadline) {
    const TimedIterator begin(line.data(), deadline), end(line.data() + line.size(), deadline);
    return std::regex_search(begin, end, re);
}

// True when `abs`, with its links followed, is still under `cwd`. A path that does not exist is judged
// by the part that does.
bool stays_inside(const std::string& cwd, const std::string& abs) {
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(platform::to_fs_path(cwd), ec);
    if (ec) return false;
    const fs::path target = fs::weakly_canonical(platform::to_fs_path(abs), ec);
    if (ec) return false;
    const fs::path r = target.lexically_relative(base);
    return !r.empty() && *r.begin() != "..";
}

std::string rel(const std::string& cwd, const std::string& to) {
    return np::relative(platform::current_dir(), cwd, to);
}

}  // namespace

bool is_fs_error(const Json& v) { return v.is_object() && v.find("error") != nullptr; }

std::expected<std::string, std::string> resolve_safe(const std::string& cwd, const std::string& p) {
    if (p.find('\0') != std::string::npos) return std::unexpected(std::string("null byte in path"));
    if (np::is_absolute(p)) return std::unexpected(std::string("absolute path not allowed; pass relative from cwd"));
    const std::string abs = np::resolve(platform::current_dir(), {cwd, p});
    const std::string r = rel(cwd, abs);
    if (r.starts_with("..") || np::is_absolute(r)) return std::unexpected(std::string("path escapes cwd"));
    if (!stays_inside(cwd, abs)) return std::unexpected(std::string("path escapes cwd"));
    return abs;
}

Json fs_read(const std::string& cwd, const std::string& p) {
    const auto safe = resolve_safe(cwd, p);
    if (!safe) return error_json(safe.error());
    auto buf = read_file(*safe);
    if (!buf) return error_json(buf.error());
    const bool truncated = buf->size() > kMaxReadBytes;
    const std::string content =
        to_utf8_text(truncated ? std::string_view(*buf).substr(0, kMaxReadBytes) : std::string_view(*buf));
    return Json::object({{"path", rel(cwd, *safe)},
                         {"bytes", static_cast<double>(buf->size())},
                         {"truncated", truncated},
                         {"content", content}});
}

Json fs_list(const std::string& cwd, const std::string& p) {
    const auto safe = resolve_safe(cwd, p);
    if (!safe) return error_json(safe.error());
    auto dirents = read_dir(*safe);
    if (!dirents) return error_json(dirents.error());
    const bool truncated = dirents->size() > kMaxListEntries;
    if (truncated) dirents->resize(kMaxListEntries);
    struct Entry {
        std::string name;
        bool is_dir;
        std::optional<std::uint64_t> size;
    };
    std::vector<Entry> entries;
    for (const auto& d : *dirents) {
        std::optional<std::uint64_t> size;
        if (d.is_file) size = stat_size(np::join({*safe, d.name}));
        entries.push_back({d.name, d.is_dir, size});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.is_dir != b.is_dir) return a.is_dir;
        return locale_compare(a.name, b.name) < 0;
    });
    Json arr = Json::array();
    for (const auto& e : entries) {
        arr.push_back(Json::object({{"name", e.name},
                                    {"is_dir", e.is_dir},
                                    {"size", e.size ? Json(static_cast<double>(*e.size)) : Json(nullptr)}}));
    }
    std::string path = rel(cwd, *safe);
    if (path.empty()) path = ".";
    return Json::object({{"path", path}, {"entries", arr}, {"truncated", truncated}});
}

Json fs_grep(const std::string& cwd, const std::string& pattern, const FsGrepOptions& opts) {
    if (pattern.empty() || str::utf16_length(pattern) > 1000) return error_json("pattern required, ≤ 1000 chars");
    // g / y would make test() stateful; only stateless flags are allowed.
    const std::string flags = opts.flags.value_or("");
    for (char c : flags) {
        if (c != 'i' && c != 'm' && c != 's' && c != 'u') {
            return error_json("unsupported regex flags: \"" + flags + "\" (allowed: i, m, s, u)");
        }
    }
    auto syntax = std::regex::ECMAScript;
    if (flags.find('i') != std::string::npos) syntax |= std::regex::icase;
    if (flags.find('m') != std::string::npos) syntax |= std::regex::multiline;
    // 's' (dotAll) and 'u' have no std::regex equivalent; lines never contain '\n'.
    std::regex re;
    try {
        re = std::regex(pattern, syntax);
    } catch (const std::regex_error& e) {
        return error_json("invalid regex: Invalid regular expression: /" + pattern + "/" + flags + ": " + e.what());
    }
    const std::string start_rel = opts.path && !opts.path->empty() ? *opts.path : ".";
    const auto start = resolve_safe(cwd, start_rel);
    if (!start) return error_json(start.error());

    Json hits = Json::array();
    std::size_t hit_count = 0;
    std::size_t files_scanned = 0;
    bool truncated = false;
    std::vector<std::string> stack{*start};
    Deadline deadline(opts.deadline_ms);
    try {
        while (!stack.empty() && hit_count < kMaxGrepMatches && files_scanned < kMaxGrepFiles) {
            const std::string dir = stack.back();
            stack.pop_back();
            auto dirents = read_dir(dir);
            if (!dirents) continue;
            for (const auto& d : *dirents) {
                if (d.is_dir) {
                    if (kSkipDirs.contains(d.name)) continue;
                    stack.push_back(np::join({dir, d.name}));
                    continue;
                }
                if (!d.is_file) continue;
                deadline.check();
                files_scanned++;
                const std::string fp = np::join({dir, d.name});
                const auto size = stat_size(fp);
                if (!size) continue;
                if (*size > 1'000'000) continue;  // skip > 1 MiB
                auto buf = read_file(fp);
                if (!buf) continue;
                // Binary-ish: skip if NUL byte in first 1024 bytes
                if (std::string_view(*buf).substr(0, 1024).find('\0') != std::string_view::npos) continue;
                const std::string text = to_utf8_text(*buf);
                std::vector<std::string> lines;
                std::size_t pos = 0;
                for (;;) {
                    const std::size_t nl = text.find('\n', pos);
                    if (nl == std::string::npos) {
                        lines.push_back(text.substr(pos));
                        break;
                    }
                    std::size_t end = nl;
                    if (end > pos && text[end - 1] == '\r') --end;
                    lines.push_back(text.substr(pos, end - pos));
                    pos = nl + 1;
                }
                for (std::size_t i = 0; i < lines.size(); ++i) {
                    if (lines[i].size() > kMaxGrepLineBytes) truncated = true;
                    if (line_matches(std::string_view(lines[i]).substr(0, kMaxGrepLineBytes), re, deadline)) {
                        hits.push_back(Json::object({{"file", rel(cwd, fp)},
                                                     {"line", static_cast<double>(i + 1)},
                                                     {"text", str::slice_units(lines[i], 400)}}));
                        if (++hit_count >= kMaxGrepMatches) {
                            truncated = true;
                            break;
                        }
                    }
                }
                if (hit_count >= kMaxGrepMatches) break;
            }
        }
    } catch (const DeadlineExceeded&) {
        truncated = true;
    } catch (const std::regex_error&) {
        truncated = true;  // the pattern needs more memory or steps than the library allows
    }
    if (files_scanned >= kMaxGrepFiles) truncated = true;
    return Json::object(
        {{"hits", hits}, {"files_scanned", static_cast<double>(files_scanned)}, {"truncated", truncated}});
}

}  // namespace lictor
