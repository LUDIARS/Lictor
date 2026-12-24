// Domain: context-injection
#pragma once
// src/skill-injector.ts: SKILL.md files in the per-session dir Claude scans.
#include <optional>
#include <string>
#include <vector>

#include "lictor/provider.hpp"

namespace lictor {

// Per-skill content cap (32 KiB).
inline constexpr std::size_t kMaxSkillBytes = 32 * 1024;

// Validate / normalize a skill name. nullopt when invalid.
std::optional<std::string> sanitize_skill_name(const std::string& name);

struct SkillInjectorOptions {
    std::string sessions_root;
};

class SkillInjector {
public:
    // Throws std::runtime_error when strategy is None or the dir cannot be made.
    SkillInjector(const std::string& session_id, SkillStrategy strategy, const SkillInjectorOptions& opts);

    const std::string& session_dir() const { return session_dir_; }
    const std::string& skills_dir() const { return skills_dir_; }
    SkillStrategy strategy() const { return strategy_; }

    // Throws std::runtime_error (invalid name / too large / write failure).
    void write_skill(const std::string& raw_name, const std::string& content);
    bool delete_skill(const std::string& raw_name);
    // Sorted directory names under skills_dir.
    std::vector<std::string> list() const;
    void cleanup();

private:
    std::string session_dir_;
    std::string skills_dir_;
    SkillStrategy strategy_;
};

struct RenderSkillMdOptions {
    std::string name;
    std::string description;
    std::string body;
};
std::string render_skill_md(const RenderSkillMdOptions& opts);

}  // namespace lictor
