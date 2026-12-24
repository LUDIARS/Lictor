// Domain: native-runtime
#pragma once
// Small Node/JS equivalents used across the port: fs helpers on UTF-8 paths,
// string helpers with JS semantics, JSON access helpers.
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "portus/json.hpp"

namespace lictor {

using Json = portus::Json;

namespace fsx {

// readFileSync(p, "utf8"): invalid UTF-8 becomes U+FFFD. nullopt when missing/unreadable.
std::optional<std::string> read_text(const std::string& path);
// Raw bytes.
std::optional<std::string> read_bytes(const std::string& path);
// writeFileSync; throws std::runtime_error on failure.
void write_text(const std::string& path, std::string_view data);
// appendFileSync; throws on failure.
void append_text(const std::string& path, std::string_view data);
// Write to a temp file in the same directory, flush it to the disk and rename it
// over the target, so readers see the old or the new content, never a part. Throws.
void write_atomic(const std::string& path, std::string_view data);
// mkdirSync(p, { recursive: true }); throws on failure.
void mkdirp(const std::string& path);
bool exists(const std::string& path);
bool is_dir(const std::string& path);
bool is_file(const std::string& path);
// readdirSync (names only, unsorted). Empty when missing.
std::vector<std::string> list_dir(const std::string& path);
// rmSync(p, { recursive, force }); never throws.
void remove_all(const std::string& path);
// unlinkSync; false when it failed.
bool remove_file(const std::string& path);
// renameSync; throws on failure.
void rename(const std::string& from, const std::string& to);
// statSync(p).mtimeMs / size; nullopt when missing.
std::optional<std::int64_t> mtime_ms(const std::string& path);
std::optional<std::uint64_t> file_size(const std::string& path);
// realpathSync; nullopt when it fails.
std::optional<std::string> real_path(const std::string& path);
// os.tmpdir()
std::string tmp_dir();
// os.hostname()
std::string hostname();

}  // namespace fsx

namespace str {

std::string trim(std::string_view s);  // String.prototype.trim
bool starts_with(std::string_view s, std::string_view p);
bool ends_with(std::string_view s, std::string_view p);
std::vector<std::string> split(std::string_view s, std::string_view sep);  // String.prototype.split(sep)
std::string join(std::span<const std::string> parts, std::string_view sep);
std::string to_lower_ascii(std::string_view s);
std::string replace_all(std::string_view s, std::string_view from, std::string_view to);
// s.slice(0, n) counted in UTF-16 units (keeps valid UTF-8 on the C++ side).
std::string slice_units(std::string_view s, std::size_t n);
std::size_t utf16_length(std::string_view s);
// encodeURIComponent
std::string encode_uri_component(std::string_view s);
// URLSearchParams serialization of one value (application/x-www-form-urlencoded)
std::string form_encode(std::string_view s);
// Number(s) for env-style strings: nullopt for NaN.
std::optional<double> to_number(std::string_view s);
// String(n)
std::string num(double n);
// randomUUID()
std::string uuid();

}  // namespace str

namespace js {

// Parse JSON; nullopt instead of throwing.
std::optional<Json> parse(std::string_view text);
// JSON.stringify(v) / JSON.stringify(v, null, indent)
std::string stringify(const Json& v, int indent = 0);
// typeof v === "string" && v ? v : nullopt  (object field helpers)
std::optional<std::string> str_field(const Json& obj, std::string_view key);
std::optional<double> num_field(const Json& obj, std::string_view key);
std::optional<bool> bool_field(const Json& obj, std::string_view key);
// obj[key] if it is a plain object
const Json* obj_field(const Json& obj, std::string_view key);
const Json* arr_field(const Json& obj, std::string_view key);
// String(v) / `${v}` for a JSON value (arrays join with ",", objects -> "[object Object]").
std::string to_string(const Json& v);
// truthiness in JS terms
bool truthy(const Json& v);
inline bool is_record(const Json& v) { return v.is_object(); }

}  // namespace js

}  // namespace lictor
