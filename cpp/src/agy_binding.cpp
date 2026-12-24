// Domain: transcript-observation
// src/agy-binding.ts
#include "lictor/agy_binding.hpp"

#include <algorithm>
#include <fstream>
#include <regex>
#include <set>
#include <stdexcept>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/fs_stat.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

const std::regex& uuid_re() {
    static const std::regex re("^[\\da-f]{8}(?:-[\\da-f]{4}){3}-[\\da-f]{12}$",
                               std::regex::ECMAScript | std::regex::icase);
    return re;
}
bool is_uuid(const std::string& s) { return std::regex_match(s, uuid_re()); }

const std::regex& streaming_re() {
    static const std::regex re(
        "^[IWEF]\\d{4}\\s+\\d{2}:\\d{2}:\\d{2}\\.\\d+\\s+\\d+\\s+conversation_manager\\.go:\\d+\\] Streaming "
        "conversation ([\\da-f-]+)\\s*$",
        std::regex::ECMAScript | std::regex::icase);
    return re;
}
const std::regex& stopping_re() {
    static const std::regex re(
        "^[IWEF]\\d{4}\\s+\\d{2}:\\d{2}:\\d{2}\\.\\d+\\s+\\d+\\s+conversation_manager\\.go:\\d+\\] Stopping "
        "conversation\\b",
        std::regex::ECMAScript);
    return re;
}

std::optional<std::string> select_raw(const std::vector<std::string>& workspace_ids,
                                      const std::optional<std::string>& logged_id,
                                      std::optional<std::int64_t> presence_created_at, std::int64_t spawned_at) {
    if (!logged_id || logged_id->empty() || !is_uuid(*logged_id) || !presence_created_at ||
        *presence_created_at < spawned_at)
        return std::nullopt;
    return workspace_ids.size() == 1 && workspace_ids[0] == *logged_id ? logged_id : std::nullopt;
}

std::string workspace_key(const std::string& path) {
    const std::string resolved = node_path::native::resolve(platform::current_dir(), {path});
#ifdef _WIN32
    return node_path::win32::js_to_lower(resolved);
#else
    return resolved;
#endif
}

std::vector<std::string> mapped_ids(const std::string& root, const std::string& cwd) {
    const std::string file = node_path::native::join({root, "cache", "last_conversations.json"});
    const auto text = fsx::read_text(file);
    if (!text) throw std::runtime_error("ENOENT: no such file or directory, open '" + file + "'");
    const Json mapping = Json::parse(*text, 512);  // throws like JSON.parse
    if (!mapping.is_object()) return {};
    const std::string key = workspace_key(cwd);
    std::vector<std::string> ids;  // insertion-ordered Set
    std::set<std::string> seen;
    for (const auto& [path, id] : mapping.members()) {
        if (id.is_string() && node_path::native::is_absolute(path) && workspace_key(path) == key &&
            seen.insert(id.as_string()).second)
            ids.push_back(id.as_string());
    }
    return ids;
}

// s.slice(-n) counted in UTF-16 units (s is valid UTF-8 after a lossy decode).
std::string slice_last_units(const std::string& s, std::size_t n) {
    const std::u32string cps = decode_utf8_lossy(s);
    std::size_t units = 0;
    std::size_t start = cps.size();
    while (start > 0) {
        const std::size_t w = cps[start - 1] > 0xFFFF ? 2 : 1;
        if (units + w > n) break;
        units += w;
        --start;
    }
    return encode_utf8(std::u32string_view(cps).substr(start));
}

}  // namespace

std::optional<std::string> select_agy_conversation(const std::vector<std::string>& workspace_ids,
                                                   const std::optional<std::string>& logged_id,
                                                   std::optional<std::int64_t> presence_created_at,
                                                   std::int64_t spawned_at) {
    using R = std::optional<std::string>;
    return contract::observe<R>(
        {"C-9", "50b59d78", "src/agy-binding.ts:8"}, {},
        [&] { return select_raw(workspace_ids, logged_id, presence_created_at, spawned_at); },
        [&](const R& result) -> contract::Verdict {
            // src/contracts/agy-binding.contract.ts
            const bool eligible = logged_id && !logged_id->empty() &&
                                  std::regex_match(*logged_id, std::regex("^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$",
                                                                          std::regex::ECMAScript | std::regex::icase)) &&
                                  workspace_ids.size() == 1 && workspace_ids[0] == *logged_id &&
                                  presence_created_at && *presence_created_at >= spawned_at;
            if (result != (eligible ? logged_id : std::nullopt)) return "agy conversation lacked matching launch evidence";
            return std::nullopt;
        });
}

std::optional<AgyConversation> bind_agy_conversation(const std::string& root, const std::string& cwd,
                                                     const std::optional<std::string>& logged_id,
                                                     std::int64_t spawned_at) {
    if (!logged_id || logged_id->empty() || !is_uuid(*logged_id)) return std::nullopt;
    const auto lock = read_presence(root, *logged_id);
    if (!lock || !select_agy_conversation(mapped_ids(root, cwd), logged_id, lock->created_at, spawned_at))
        return std::nullopt;
    const std::string path = node_path::native::join({root, "conversations", *logged_id + ".db"});
    const auto st = fsx::lstat_file(path);
    if (!st) throw std::runtime_error("ENOENT: no such file or directory, lstat '" + path + "'");
    if (!st->is_file) return std::nullopt;
    return AgyConversation{*logged_id, path, lock->identity};
}

std::optional<AgyPresence> read_presence(const std::string& root, const std::string& id) {
    const auto st = fsx::lstat_file(node_path::native::join({root, "presence", id + ".lock"}));
    if (!st || !st->is_file) return std::nullopt;
    const long long birth_ns = st->birth_sec * 1000000000LL + st->birth_nsec;
    const long long birth_ms = st->birth_sec * 1000LL + st->birth_nsec / 1000000LL;
    return AgyPresence{birth_ms, st->dev + ":" + st->ino + ":" + std::to_string(birth_ns)};
}

AgyConversationLog::Scan AgyConversationLog::scan() {
    const std::uint64_t size = fsx::file_size(path_).value_or(0);
    if (size < offset_) throw std::runtime_error("agy log was truncated");
    if (size == offset_) return {id_, true};
    std::ifstream in(platform::to_fs_path(path_), std::ios::binary);
    if (!in) throw std::runtime_error("ENOENT: no such file or directory, open '" + path_ + "'");
    std::string buffer(static_cast<std::size_t>(std::min<std::uint64_t>(size - offset_, 128 * 1024)), '\0');
    in.seekg(static_cast<std::streamoff>(offset_));
    in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const std::size_t length = static_cast<std::size_t>(in.gcount());
    offset_ += length;
    const std::string chunk = encode_utf8(decode_utf8_lossy(std::string_view(buffer.data(), length)));
    std::vector<std::string> lines = str::split(remainder_ + chunk, "\n");
    remainder_ = lines.empty() ? std::string() : slice_last_units(lines.back(), 1024);
    if (!lines.empty()) lines.pop_back();
    for (const auto& line : lines) {
        std::smatch match;
        if (std::regex_search(line, match, streaming_re()) && is_uuid(match[1].str())) id_ = match[1].str();
        else if (std::regex_search(line, stopping_re())) id_ = std::nullopt;
    }
    return {id_, offset_ == size && remainder_.empty()};
}

}  // namespace lictor
