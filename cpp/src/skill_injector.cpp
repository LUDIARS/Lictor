// Domain: context-injection
// src/skill-injector.ts
#include "lictor/skill_injector.hpp"

#include <algorithm>
#include <regex>
#include <stdexcept>

#include "lictor/js_json.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"

namespace lictor {

namespace np = node_path::native;

std::optional<std::string> sanitize_skill_name(const std::string& name) {
    const std::string trimmed = node_path::win32::js_to_lower(str::trim(name));
    static const std::regex re("^[a-z][a-z0-9-]{0,63}$", std::regex::ECMAScript);
    // `$` in a non-multiline JS regex matches only at the very end.
    if (trimmed.find('\n') != std::string::npos || !std::regex_match(trimmed, re)) return std::nullopt;
    return trimmed;
}

SkillInjector::SkillInjector(const std::string& session_id, SkillStrategy strategy, const SkillInjectorOptions& opts)
    : strategy_(strategy) {
    if (strategy == SkillStrategy::None) {
        throw std::runtime_error("SkillInjector should not be constructed when provider.supportsSkills is false");
    }
    session_dir_ = np::join({opts.sessions_root, session_id});
    skills_dir_ = np::join({session_dir_, ".claude", "skills"});
    fsx::mkdirp(skills_dir_);
}

void SkillInjector::write_skill(const std::string& raw_name, const std::string& content) {
    const auto name = sanitize_skill_name(raw_name);
    if (!name) throw std::runtime_error("invalid skill name: " + js_quote(raw_name));
    if (content.size() > kMaxSkillBytes) {
        throw std::runtime_error("skill " + *name + ": content exceeds " + std::to_string(kMaxSkillBytes) + " bytes");
    }
    const std::string dir = np::join({skills_dir_, *name});
    fsx::mkdirp(dir);
    fsx::write_text(np::join({dir, "SKILL.md"}), content);
}

bool SkillInjector::delete_skill(const std::string& raw_name) {
    const auto name = sanitize_skill_name(raw_name);
    if (!name) return false;
    fsx::remove_all(np::join({skills_dir_, *name}));
    return true;
}

std::vector<std::string> SkillInjector::list() const {
    std::vector<std::string> out;
    for (const auto& n : fsx::list_dir(skills_dir_))
        if (fsx::is_dir(np::join({skills_dir_, n}))) out.push_back(n);
    std::sort(out.begin(), out.end());
    return out;
}

void SkillInjector::cleanup() { fsx::remove_all(session_dir_); }

std::string render_skill_md(const RenderSkillMdOptions& opts) {
    // description.replace(/\r?\n/g, " ").trim()
    std::string desc;
    for (std::size_t i = 0; i < opts.description.size(); ++i) {
        const char c = opts.description[i];
        if (c == '\r' && i + 1 < opts.description.size() && opts.description[i + 1] == '\n') {
            desc += ' ';
            ++i;
        } else if (c == '\n') {
            desc += ' ';
        } else {
            desc += c;
        }
    }
    const std::string safe_desc = str::trim(desc);
    return "---\nname: " + opts.name + "\ndescription: " + safe_desc + "\n---\n\n" + str::trim(opts.body) + "\n";
}

}  // namespace lictor
