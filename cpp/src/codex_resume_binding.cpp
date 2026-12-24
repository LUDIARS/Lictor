// Domain: codex-runtime-bridge
// src/codex-resume-binding.ts
#include "lictor/codex_resume_binding.hpp"

#include <regex>

#include "lictor/js_date.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

std::optional<std::string> explicit_codex_resume_thread_id(const std::vector<std::string>& args) {
    if (args.empty() || args[0] != "resume") return std::nullopt;
    if (args.size() < 2 || args[1].empty()) return std::nullopt;
    static const std::regex re("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$",
                               std::regex::ECMAScript | std::regex::icase);
    if (!std::regex_match(args[1], re)) return std::nullopt;
    return str::to_lower_ascii(args[1]);
}

bool is_resume_relay_record(const std::string& line, double since_ms) {
    const auto value = js::parse(line);
    if (!value || !(value->is_object() || value->is_array())) return false;
    const Json* ts = value->is_object() ? value->find("timestamp") : nullptr;
    if (!ts || !ts->is_string()) return false;
    const auto ms = js_date_parse(ts->as_string());
    return ms && *ms >= since_ms;
}

}  // namespace lictor
