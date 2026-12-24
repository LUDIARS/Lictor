// Domain: transcript-observation
// src/auto-title.ts
#include "lictor/auto_title.hpp"

#include <vector>

#include "lictor/js_json.hpp"
#include "lictor/node_path.hpp"

namespace lictor {

namespace {

// String(v) for a JSON value.
std::string js_string(const Json& v) {
    if (v.is_string()) return v.as_string();
    if (v.is_number()) return js_number_to_string(v.as_number());
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_null()) return "null";
    if (v.is_array()) {
        std::string out;
        bool first = true;
        for (const auto& item : v.items()) {
            if (!first) out += ",";
            first = false;
            if (!item.is_null()) out += js_string(item);
        }
        return out;
    }
    return "[object Object]";
}

std::string clip(const std::string& s, std::size_t max) {
    if (str::utf16_length(s) <= max) return s;
    return str::slice_units(s, max - 1 > 1 ? max - 1 : 1) + "…";
}

std::optional<std::string> persona_short(const std::optional<ConcordiaPersona>& persona,
                                         const std::optional<std::string>& role_label) {
    if (role_label && !role_label->empty()) return clip(*role_label, 24);
    if (persona && persona->is_object()) {
        if (const Json* name = persona->find("name"); name && js::truthy(*name)) return clip(js_string(*name), 24);
        if (const Json* role = persona->find("role"); role && js::truthy(*role)) return clip(js_string(*role), 24);
    }
    return std::nullopt;
}

}  // namespace

std::string build_auto_title(const AutoTitleOptions& opts) {
    std::vector<std::string> segments;
    if (const auto tag = persona_short(opts.persona, opts.role_label)) segments.push_back("[" + *tag + "]");

    const std::string repo_leaf = opts.stat && !opts.stat->repo_path.empty()
                                      ? node_path::native::basename(opts.stat->repo_path)
                                      : node_path::native::basename(opts.cwd);
    if (!repo_leaf.empty()) segments.push_back(repo_leaf);

    if (opts.stat && opts.stat->branch && !opts.stat->branch->empty() && *opts.stat->branch != "HEAD") {
        segments.push_back("· " + *opts.stat->branch);
    }

    if (opts.stat) {
        std::string marks;
        if (opts.stat->dirty) marks += "●";
        if (opts.stat->unpushed_count > 0) marks += "↑" + std::to_string(opts.stat->unpushed_count);
        if (!marks.empty()) segments.push_back(marks);
    }
    return str::trim(str::join(segments, " "));
}

}  // namespace lictor
