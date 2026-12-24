// Domain: transcript-observation
#pragma once
// src/agy-binding.ts — bind this PTY's agy conversation from launch evidence.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lictor {

// contract C-9 (observe), src/agy-binding.ts:8.
std::optional<std::string> select_agy_conversation(std::span<const std::string> workspace_ids,
                                                   const std::optional<std::string>& logged_id,
                                                   std::optional<std::int64_t> presence_created_at,
                                                   std::int64_t spawned_at);

struct AgyConversation {
    std::string id;
    std::string path;
    std::string presence_identity;
};

// Throws (like the TS) when the cache / database file is missing or invalid.
std::optional<AgyConversation> bind_agy_conversation(const std::string& root, const std::string& cwd,
                                                     const std::optional<std::string>& logged_id,
                                                     std::int64_t spawned_at);

struct AgyPresence {
    std::int64_t created_at;  // birthtimeMs
    std::string identity;     // "<dev>:<ino>:<birthtimeNs>"
};
std::optional<AgyPresence> read_presence(const std::string& root, const std::string& id);

// Read only operational records from the log for this invocation.
class AgyConversationLog {
public:
    explicit AgyConversationLog(std::string path) : path_(std::move(path)) {}

    struct Scan {
        std::optional<std::string> id;
        bool caught_up = false;
    };
    // Throws when the log was truncated.
    Scan scan();

private:
    std::string path_;
    std::uint64_t offset_ = 0;
    std::string remainder_;
    std::optional<std::string> id_;
};

}  // namespace lictor
