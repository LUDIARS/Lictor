// Domain: permission-governance
// src/permission-notify.ts
#include "lictor/permission_notify.hpp"

#include <regex>

namespace lictor {

namespace {
const std::regex& permission_pattern() {
    static const std::regex r("permission", std::regex::ECMAScript | std::regex::icase);
    return r;
}
const std::regex& idle_pattern() {
    static const std::regex r("waiting for your input|idle", std::regex::ECMAScript | std::regex::icase);
    return r;
}
const std::regex& tool_pattern() {
    static const std::regex r(R"(to use\s+([A-Za-z_][\w.-]*))", std::regex::ECMAScript);
    return r;
}
}  // namespace

NotificationClassification classify_notification(const Json& message) {
    if (!message.is_string() || str::trim(message.as_string()).empty()) return {"unknown", std::nullopt};
    const std::string& text = message.as_string();
    std::optional<std::string> tool_name;
    std::smatch m;
    if (std::regex_search(text, m, tool_pattern())) tool_name = m[1].str();
    // 許可判定を先に見る。 "permission" を含む message は待機催促ではない。
    if (std::regex_search(text, permission_pattern())) return {"permission", tool_name};
    if (std::regex_search(text, idle_pattern())) return {"idle", tool_name};
    return {"unknown", tool_name};
}

}  // namespace lictor
