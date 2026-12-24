// Domain: transcript-observation
#pragma once
// src/agy-database.ts — read agy step rows (node:sqlite -> SQLite C API).
#include <cstdint>
#include <string>
#include <vector>

#include "lictor/agy_steps.hpp"

namespace lictor {

// Rows with idx > cursor (user / assistant / tool), ordered by idx, at most
// limit. Opens the database read-only; throws std::runtime_error on SQLite errors.
std::vector<AgyRow> read_agy_rows(const std::string& path, std::int64_t cursor, std::int64_t limit);

}  // namespace lictor
