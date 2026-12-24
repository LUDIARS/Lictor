// Domain: bridge-attach
#pragma once
// src/attach/attach-mailbox.ts: the bridge-attach mailbox (one JSON file per
// item under <attach-dir>/<claude-session-id>/inbox/). The deliver hook's own
// copy of take_mail lives in file_hooks.cpp; both follow the same rules.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor::attach {

inline constexpr std::size_t kMailItemMaxChars = 16'000;
inline constexpr std::size_t kMailboxMaxItems = 50;
inline constexpr std::size_t kDeliveredKeep = 50;

struct MailItem {
    std::string text;
    std::optional<std::string> source;
    std::string received_at;
    std::optional<double> dropped_before;
};
Json mail_item_json(const MailItem& item);  // {text, source, received_at, dropped_before?}

struct MailDrain {
    std::vector<MailItem> items;
    double dropped = 0;
};

struct MailboxPaths {
    std::string root;
    std::string inbox;
    std::string delivered;
};

std::optional<MailboxPaths> mailbox_paths(const std::string& attach_dir, const std::string& claude_session_id);
void prepare_mailbox(const MailboxPaths& paths);
// now_ms defaults to Date.now(). Throws when the file cannot be written.
bool post_mail(const MailboxPaths& paths, const std::string& text, const std::optional<std::string>& source,
               std::optional<std::int64_t> now_ms = std::nullopt, std::size_t max_items = kMailboxMaxItems);
MailDrain take_mail(const MailboxPaths& paths);
void remove_mailbox(const MailboxPaths& paths);

}  // namespace lictor::attach
