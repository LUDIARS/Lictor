// Domain: context-injection
#include "lictor/pending_stat_instructions.hpp"

#include <regex>

namespace lictor {

namespace {
constexpr std::size_t kMaxEntries = 20;
constexpr std::size_t kMaxInstructionBytes = 32 * 1024;
}  // namespace

std::optional<std::string> PendingStatInstructions::remember(const Json& task) {
    static const std::regex task_id(R"(^[1-9]\d{0,15}$)");
    if (task.at("kind") != Json("stat-collect")) return std::nullopt;
    const Json* payload = task.find("payload");
    if (!payload || !(payload->is_object() || payload->is_array())) return std::nullopt;
    const Json& trigger = payload->at("trigger");
    if (trigger != Json("interval") && trigger != Json("idle")) return std::nullopt;

    const Json* raw_id = task.find("id");
    const std::string id = raw_id ? js::to_string(*raw_id) : "undefined";
    const Json* instructions = payload->find("instructions");
    if (!std::regex_match(id, task_id) || !instructions || !instructions->is_string() ||
        instructions->as_string().empty() || instructions->as_string().size() > kMaxInstructionBytes)
        return std::nullopt;

    std::erase_if(entries_, [&](const auto& e) { return e.first == id; });
    entries_.emplace_back(id, instructions->as_string());
    if (entries_.size() > kMaxEntries) entries_.erase(entries_.begin());
    return id;
}

std::optional<std::string> PendingStatInstructions::get(const std::string& id) const {
    for (const auto& [k, v] : entries_)
        if (k == id) return v;
    return std::nullopt;
}

}  // namespace lictor
