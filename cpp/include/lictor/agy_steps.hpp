// Domain: transcript-observation
#pragma once
// src/agy-steps.ts — decode one row of agy's SQLite `steps` table.
#include <cstdint>
#include <optional>
#include <string>

namespace lictor {

inline constexpr int AGY_USER = 14;
inline constexpr int AGY_ASSISTANT = 15;
inline constexpr int AGY_TOOL = 132;
inline constexpr int AGY_DONE = 3;

struct AgyRow {
    std::int64_t idx = 0;
    int step_type = 0;  // AGY_USER | AGY_ASSISTANT | AGY_TOOL
    std::int64_t status = 0;
    std::int64_t step_format = 0;
    std::optional<std::string> metadata;      // BLOB or NULL
    std::optional<std::string> step_payload;  // BLOB or NULL
};

struct AgyAssistantStep {
    std::int64_t idx = 0;
    std::int64_t status = 0;
    std::optional<std::string> text;
    bool published = false;
    bool has_tool_calls = false;
};

// AgyStep union: kind selects the fields that are meaningful.
//   Assistant: idx status text published has_tool_calls
//   User:      idx text timestamp
//   Tool:      idx name id
//   Unreadable: idx
struct AgyStep {
    enum class Kind { Assistant, User, Tool, Unreadable };
    Kind kind = Kind::Unreadable;
    std::int64_t idx = 0;
    std::int64_t status = 0;
    std::optional<std::string> text;
    bool published = false;
    bool has_tool_calls = false;
    std::optional<std::int64_t> timestamp;
    std::string name;
    std::string id;

    AgyAssistantStep assistant() const { return {idx, status, text, published, has_tool_calls}; }
};

// contract C-10 (observe), src/agy-steps.ts:41.
AgyStep decode_agy_step(const AgyRow& row);

}  // namespace lictor
