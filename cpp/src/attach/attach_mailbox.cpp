// Domain: bridge-attach
// src/attach/attach-mailbox.ts
#include "lictor/attach/attach_mailbox.hpp"

#include <algorithm>
#include <cmath>

#include "lictor/attach/attach_policy.hpp"
#include "lictor/node_path.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor::attach {

namespace {

namespace np = node_path::native;

// /^\d{13}-\d+-\d+\.json$/
bool is_mail_file(const std::string& name) {
    if (!name.ends_with(".json")) return false;
    const auto parts = str::split(std::string_view(name).substr(0, name.size() - 5), "-");
    if (parts.size() != 3 || parts[0].size() != 13) return false;
    return std::all_of(parts.begin(), parts.end(), [](const std::string& p) {
        return !p.empty() && std::all_of(p.begin(), p.end(), [](char c) { return c >= '0' && c <= '9'; });
    });
}

// File name order (time-pid-sequence) = arrival order.
std::vector<std::string> mail_files(const std::string& dir) {
    std::vector<std::string> out;
    for (auto& name : fsx::list_dir(dir)) {
        if (is_mail_file(name)) out.push_back(std::move(name));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::uint64_t sequence = 0;

std::optional<MailItem> parse_mail(const std::string& raw) {
    const auto v = js::parse(raw);
    if (!v || !v->is_object()) return std::nullopt;
    const Json* text = v->find("text");
    const Json* at = v->find("received_at");
    if (!text || !text->is_string() || !at || !at->is_string()) return std::nullopt;
    MailItem m{text->as_string(), std::nullopt, at->as_string(), std::nullopt};
    if (const Json* s = v->find("source"); s && s->is_string()) m.source = s->as_string();
    if (const Json* d = v->find("dropped_before"); d && d->is_number()) {
        const double n = d->as_number();
        if (std::isfinite(n) && std::floor(n) == n && std::fabs(n) <= 9007199254740991.0) m.dropped_before = n;
    }
    return m;
}

void prune_delivered(const MailboxPaths& paths, std::size_t keep = kDeliveredKeep) {
    const auto delivered = mail_files(paths.delivered);
    for (std::size_t i = 0; i + keep < delivered.size(); ++i) {
        fsx::remove_all(np::join({paths.delivered, delivered[i]}));
    }
}

}  // namespace

Json mail_item_json(const MailItem& item) {
    Json out = Json::object({{"text", item.text},
                             {"source", item.source ? Json(*item.source) : Json(nullptr)},
                             {"received_at", item.received_at}});
    if (item.dropped_before) out.set("dropped_before", *item.dropped_before);
    return out;
}

std::optional<MailboxPaths> mailbox_paths(const std::string& attach_dir, const std::string& claude_session_id) {
    if (!is_valid_claude_session_id(claude_session_id)) return std::nullopt;
    const std::string root = np::join({attach_dir, claude_session_id});
    return MailboxPaths{root, np::join({root, "inbox"}), np::join({root, "delivered"})};
}

void prepare_mailbox(const MailboxPaths& paths) {
    fsx::mkdirp(paths.inbox);
    fsx::mkdirp(paths.delivered);
}

bool post_mail(const MailboxPaths& paths, const std::string& text, const std::optional<std::string>& source,
               std::optional<std::int64_t> now_ms, std::size_t max_items) {
    if (str::trim(text).empty()) return false;
    const std::int64_t now = now_ms.value_or(rt::now_ms());
    prepare_mailbox(paths);
    const auto pending = mail_files(paths.inbox);
    const std::size_t overflow = pending.size() + 1 > max_items ? pending.size() + 1 - max_items : 0;
    for (std::size_t i = 0; i < overflow && i < pending.size(); ++i) {
        fsx::remove_all(np::join({paths.inbox, pending[i]}));
    }
    const std::size_t dropped = std::min(overflow, pending.size());
    MailItem item;
    item.text = str::utf16_length(text) > kMailItemMaxChars
                    ? str::slice_units(text, kMailItemMaxChars) + "\n…(truncated)"
                    : text;
    item.source = source;
    item.received_at = rt::iso_from_ms(now);
    if (dropped > 0) item.dropped_before = static_cast<double>(dropped);
    sequence += 1;
    std::string stamp = std::to_string(now);
    if (stamp.size() < 13) stamp.insert(0, 13 - stamp.size(), '0');
    const std::string name = stamp + "-" + std::to_string(proc::self_pid()) + "-" + std::to_string(sequence) + ".json";
    // 書きかけを読ませないよう、 inbox の外で書いてから移す。
    const std::string tmp = np::join({paths.root, name + ".tmp"});
    fsx::write_text(tmp, js::stringify(mail_item_json(item), 2));
    fsx::rename(tmp, np::join({paths.inbox, name}));
    return true;
}

MailDrain take_mail(const MailboxPaths& paths) {
    MailDrain drain;
    for (const auto& name : mail_files(paths.inbox)) {
        const std::string target = np::join({paths.delivered, name});
        try {
            fsx::mkdirp(paths.delivered);
            fsx::rename(np::join({paths.inbox, name}), target);
        } catch (...) {
            continue;  // 別の hook が先に取り出した
        }
        const auto raw = fsx::read_text(target);
        if (!raw) continue;
        auto item = parse_mail(*raw);
        if (!item) continue;
        drain.dropped += item->dropped_before.value_or(0);
        drain.items.push_back(std::move(*item));
    }
    prune_delivered(paths);
    return drain;
}

void remove_mailbox(const MailboxPaths& paths) { fsx::remove_all(paths.root); }

}  // namespace lictor::attach
