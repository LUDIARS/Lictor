// Domain: permission-governance
// src/permission-audit-report.ts
#include "lictor/permission_audit_report.hpp"

#include <algorithm>
#include <regex>
#include <set>
#include <utility>

#include "lictor/active_repos.hpp"
#include "lictor/numeric.hpp"
#include "lictor/permission_audit.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

const Json* field(const Json& entry, std::string_view key) { return entry.is_object() ? entry.find(key) : nullptr; }

// `${value}` for the JSON values an audit line can hold.
std::string to_js_string(const Json* value) {
    if (!value) return "undefined";
    if (value->is_string()) return value->as_string();
    if (value->is_null()) return "null";
    if (value->is_bool()) return value->as_bool() ? "true" : "false";
    if (value->is_number()) return str::num(value->as_number());
    if (value->is_array()) {
        std::vector<std::string> parts;
        for (const Json& item : value->items()) parts.push_back(item.is_null() ? "" : to_js_string(&item));
        return str::join(parts, ",");
    }
    return "[object Object]";
}

bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

// s.split(/\s+/).filter(Boolean)
std::vector<std::string> split_words(std::string_view s) {
    std::vector<std::string> words;
    std::u32string cur;
    for (char32_t c : decode_utf8_lossy(s)) {
        if (is_js_space(c)) {
            if (!cur.empty()) words.push_back(encode_utf8(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) words.push_back(encode_utf8(cur));
    return words;
}

std::string summary_of(const Json& entry) {
    const Json* s = field(entry, "summary");
    if (!s || s->is_null()) return "";
    return to_js_string(s);
}

std::vector<std::string> evasion_of(const Json& entry) {
    std::vector<std::string> out;
    const Json* e = field(entry, "evasion");
    if (!e || !e->is_array()) return out;
    for (const Json& flag : e->items()) out.push_back(to_js_string(&flag));
    return out;
}

bool outcome_is(const Json& entry, std::string_view outcome) {
    const Json* o = field(entry, "outcome");
    return o && o->is_string() && o->as_string() == outcome;
}

std::vector<AuditGroup> collect(const std::vector<const Json*>& entries) {
    std::vector<std::pair<std::string, AuditGroup>> groups;  // Map: insertion order
    for (const Json* entry : entries) {
        const std::string key = group_key(*entry);
        const Json* tool = field(*entry, "tool");
        Json id_arr = Json::array();
        id_arr.push_back(tool ? *tool : Json());
        id_arr.push_back(key);
        const std::string id = js::stringify(id_arr);
        auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == id; });
        if (it != groups.end()) {
            AuditGroup& existing = it->second;
            existing.count += 1;
            for (const auto& flag : evasion_of(*entry)) {
                if (std::find(existing.evasion.begin(), existing.evasion.end(), flag) == existing.evasion.end()) {
                    existing.evasion.push_back(flag);
                }
            }
            continue;
        }
        groups.emplace_back(id, AuditGroup{to_js_string(tool), key, 1, evasion_of(*entry), summary_of(*entry)});
    }
    std::vector<AuditGroup> out;
    for (auto& g : groups) out.push_back(std::move(g.second));
    std::stable_sort(out.begin(), out.end(), [](const AuditGroup& a, const AuditGroup& b) { return b.count < a.count; });
    return out;
}

std::string pad_start(const std::string& s, std::size_t width) {
    return s.size() >= width ? s : std::string(width - s.size(), ' ') + s;
}

// new Date(`${value}T00:00:00Z`) for the ISO date forms (YYYY, YYYY-MM,
// YYYY-MM-DD); nullopt = Invalid Date. Days past the month's end roll over as
// in V8.
std::optional<std::int64_t> parse_date_arg(const std::string& value) {
    static const std::regex re(R"(^(\d{4})(?:-(\d{2})(?:-(\d{2}))?)?$)", std::regex::ECMAScript);
    std::smatch m;
    if (!std::regex_match(value, m, re)) return std::nullopt;
    // The pattern leaves only digits, so each field parses.
    const auto field = [&](std::size_t i) { return m[i].matched ? parse_int<int>(m[i].str()).value() : 1; };
    const int y = field(1);
    const int mo = field(2);
    const int d = field(3);
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return std::nullopt;
    // days_from_civil (Howard Hinnant)
    const int yy = y - (mo <= 2 ? 1 : 0);
    const int era = (yy >= 0 ? yy : yy - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(yy - era * 400);
    const unsigned mp = static_cast<unsigned>(mo + (mo > 2 ? -3 : 9));
    const unsigned doy = (153 * mp + 2) / 5;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const std::int64_t days = static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468 + (d - 1);
    return days * 86'400'000;
}

}  // namespace

std::string group_label(const AuditGroup& group) {
    return group.key == group.tool ? group.tool : group.tool + "(" + group.key + ")";
}

std::vector<Json> parse_audit_lines(const std::string& raw) {
    std::vector<Json> entries;
    std::size_t start = 0;
    while (start <= raw.size()) {
        std::size_t nl = raw.find('\n', start);
        std::string line = raw.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (nl != std::string::npos && !line.empty() && line.back() == '\r') line.pop_back();
        if (!str::trim(line).empty()) {
            // 壊れた行は飛ばす (追記の途中で読んだ場合など)。
            if (auto parsed = js::parse(line)) entries.push_back(std::move(*parsed));
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return entries;
}

std::string group_key(const Json& entry) {
    const Json* tool = field(entry, "tool");
    if (!tool || !tool->is_string() || tool->as_string() != "Bash") return to_js_string(tool);
    const auto words = split_words(summary_of(entry));
    if (words.empty()) return "Bash";
    static const std::regex sub(R"(^[a-z][a-z0-9:_-]*$)", std::regex::ECMAScript);
    const bool is_subcommand = words.size() > 1 && std::regex_search(words[1], sub);
    return is_subcommand ? words[0] + " " + words[1] : words[0];
}

AuditSummary summarize_audit(const std::vector<Json>& entries) {
    // PreToolUse cannot know whether Claude will prompt, so it first appends an
    // auto-allowed candidate. A later Notification appends another event with
    // the same request id. Reconcile those events here so prompted operations
    // are never reported as having run without human confirmation.
    std::set<std::string> requests_with_later_outcome;
    for (const Json& entry : entries) {
        const Json* id = field(entry, "request_id");
        if (!outcome_is(entry, "auto-allowed") && id && id->is_string()) requests_with_later_outcome.insert(id->as_string());
    }
    std::vector<const Json*> auto_allowed;
    for (const Json& entry : entries) {
        if (!outcome_is(entry, "auto-allowed")) continue;
        const Json* id = field(entry, "request_id");
        if (id && id->is_string() && requests_with_later_outcome.count(id->as_string())) continue;
        auto_allowed.push_back(&entry);
    }
    AuditSummary summary;
    summary.total = entries.size();
    summary.auto_allowed = auto_allowed.size();
    for (const Json& entry : entries) {
        if (outcome_is(entry, "prompted")) summary.prompted += 1;
    }
    std::vector<const Json*> unruled;
    for (const Json* entry : auto_allowed) {
        const Json* rule = field(*entry, "rule");
        if (rule && rule->is_null()) unruled.push_back(entry);
    }
    std::vector<const Json*> evasive;
    for (const Json& entry : entries) {
        if (!evasion_of(entry).empty()) evasive.push_back(&entry);
    }
    summary.unruled = collect(unruled);
    summary.evasive = collect(evasive);
    return summary;
}

std::string format_audit_summary(const AuditSummary& summary) {
    std::vector<std::string> lines;
    lines.push_back("permission audit: " + std::to_string(summary.total) + " 件 (自動許可 " +
                    std::to_string(summary.auto_allowed) + " / 人間確認 " + std::to_string(summary.prompted) + ")");
    lines.push_back("");
    lines.push_back("■ 規則に載っていないまま自動で通ったもの (settings.json allow 漏れ候補)");
    if (summary.unruled.empty()) lines.push_back("  (なし)");
    for (std::size_t i = 0; i < summary.unruled.size() && i < 20; ++i) {
        const auto& group = summary.unruled[i];
        lines.push_back("  " + pad_start(std::to_string(group.count), 4) + "  " + group_label(group) +
                        "  例: " + str::slice_units(group.sample, 80));
    }
    lines.push_back("");
    lines.push_back("■ prefix 規則を素通りしうる形");
    if (summary.evasive.empty()) lines.push_back("  (なし)");
    for (std::size_t i = 0; i < summary.evasive.size() && i < 20; ++i) {
        const auto& group = summary.evasive[i];
        lines.push_back("  " + pad_start(std::to_string(group.count), 4) + "  " + group_label(group) + "  [" +
                        str::join(group.evasion, ",") + "]");
    }
    return str::join(lines, "\n");
}

std::string report_permission_audit(const std::vector<std::string>& args) {
    const auto file_it = std::find(args.begin(), args.end(), "--file");
    if (file_it != args.end() && file_it + 1 != args.end() && !(file_it + 1)->empty()) {
        return report_audit_file(*(file_it + 1));
    }
    const auto date_it = std::find(args.begin(), args.end(), "--date");
    std::optional<std::int64_t> date;
    if (date_it != args.end() && date_it + 1 != args.end() && !(date_it + 1)->empty()) {
        date = parse_date_arg(*(date_it + 1));
        if (!date) return "permission audit: --date は YYYY-MM-DD で指定してください";
    } else {
        date = rt::now_ms();
    }
    return report_audit_file(audit_path(resolve_active_repos_dir(), *date));
}

std::string report_audit_file(const std::string& path) {
    const auto raw = fsx::read_text(path);
    if (!raw) {
        std::string message;
        if (!fsx::exists(path)) message = "ENOENT: no such file or directory, open '" + path + "'";
        else if (fsx::is_dir(path)) message = "EISDIR: illegal operation on a directory, read";
        else message = "EACCES: permission denied, open '" + path + "'";
        return "permission audit: 読めません (" + path + "): " + message;
    }
    return format_audit_summary(summarize_audit(parse_audit_lines(*raw)));
}

}  // namespace lictor
