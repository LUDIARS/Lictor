// Domain: permission-governance
// src/permission-audit.ts
#include "lictor/permission_audit.hpp"

#include "lictor/node_path.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

constexpr std::size_t kSummaryLimit = 400;

// JS \s (WhiteSpace + LineTerminator).
bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

// text.replace(/\s+/g, " ")
std::string collapse_whitespace(std::string_view text) {
    const std::u32string in = decode_utf8_lossy(text);
    std::u32string out;
    bool in_space = false;
    for (char32_t c : in) {
        if (is_js_space(c)) {
            if (!in_space) out.push_back(U' ');
            in_space = true;
        } else {
            out.push_back(c);
            in_space = false;
        }
    }
    return encode_utf8(out);
}

}  // namespace

Json PermissionAuditEntry::to_json() const {
    Json evasion_json = Json::array();
    for (const auto& code : evasion) evasion_json.push_back(code);
    Json out = Json::object({{"ts", ts},
                             {"session_id", session_id ? Json(*session_id) : Json()},
                             {"cwd", cwd},
                             {"tool", tool},
                             {"summary", summary},
                             {"permission_mode", permission_mode ? Json(*permission_mode) : Json()},
                             {"outcome", outcome},
                             {"request_id", request_id},
                             {"rule", rule ? rule->to_json() : Json()},
                             {"evasion", evasion_json}});
    if (message) out.set("message", *message);
    if (decision) out.set("decision", *decision);
    return out;
}

std::string summarize_tool_input(const std::string& /*tool_name*/, const std::optional<Json>& tool_input) {
    const Json empty = Json::object();
    const Json& input = tool_input && tool_input->is_object() ? *tool_input : empty;
    std::optional<std::string> core;
    for (const char* key : {"command", "file_path", "path", "url", "query"}) {
        const Json* v = input.find(key);
        if (v && v->is_string()) {
            std::string trimmed = str::trim(v->as_string());
            if (!trimmed.empty()) {
                core = std::move(trimmed);
                break;
            }
        }
    }
    std::string text;
    if (core) {
        text = *core;
    } else {
        try {
            text = (tool_input && !tool_input->is_null()) ? js::stringify(*tool_input) : "{}";
        } catch (...) {
            text = "";
        }
    }
    const std::string flattened = str::trim(collapse_whitespace(text));
    return str::utf16_length(flattened) > kSummaryLimit ? str::slice_units(flattened, kSummaryLimit) + "…" : flattened;
}

std::string audit_path(const std::string& dir, std::int64_t date_ms) {
    const std::string iso = rt::iso_from_ms(date_ms).substr(0, 10);
    return node_path::native::join({dir, "permission-audit-" + iso + ".jsonl"});
}

PermissionAuditWriter create_permission_audit_writer(const std::string& dir, std::function<std::int64_t()> now) {
    if (!now) now = [] { return rt::now_ms(); };
    try {
        fsx::mkdirp(dir);
    } catch (...) {
        return {[](const PermissionAuditEntry&) {}, std::nullopt};
    }
    PermissionAuditWriter writer;
    writer.path = audit_path(dir, now());
    writer.write = [dir, now](const PermissionAuditEntry& entry) {
        try {
            fsx::append_text(audit_path(dir, now()), js::stringify(entry.to_json()) + "\n");
        } catch (...) {
            // 監査の失敗で許可経路を止めない。
        }
    };
    return writer;
}

}  // namespace lictor
