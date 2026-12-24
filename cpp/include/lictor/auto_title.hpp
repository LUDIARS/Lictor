// Domain: transcript-observation
#pragma once
// src/auto-title.ts
#include <optional>
#include <string>

#include "lictor/concordia_types.hpp"
#include "lictor/stat.hpp"

namespace lictor {

struct AutoTitleOptions {
    std::optional<ConcordiaPersona> persona;  // nullopt = null
    std::optional<std::string> role_label;
    std::optional<RepoStat> stat;
    std::string cwd;
};

std::string build_auto_title(const AutoTitleOptions& opts);

}  // namespace lictor
