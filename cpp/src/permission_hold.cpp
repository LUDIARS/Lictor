// Domain: permission-governance
// src/permission-hold.ts
#include "lictor/permission_hold.hpp"

#include <algorithm>
#include <utility>

#include "lictor/rt.hpp"

namespace lictor {

namespace {

constexpr std::size_t kFinishedTools = 64;

std::string gate_id(const std::string& request_id) { return "permission:" + request_id; }

}  // namespace

PermissionHold::PermissionHold(std::shared_ptr<PendingQuestionGate> gate, After after) : gate_(std::move(gate)), after_(std::move(after)) {
    if (!after_) after_ = [](int ms, std::function<void()> run) { rt::set_timeout(ms, std::move(run)); };
}

void PermissionHold::asked(const std::string& request_id, std::optional<std::string> tool_use_id) {
    if (tool_use_id && std::find(finished_.begin(), finished_.end(), *tool_use_id) != finished_.end()) return;
    open_.push_back({request_id, std::move(tool_use_id)});
    gate_->open_question(gate_id(request_id), "permission");
}

template <class Which>
void PermissionHold::close(Which which) {
    const auto closing = std::stable_partition(open_.begin(), open_.end(), [&](const Open& item) { return !which(item); });
    std::vector<std::string> ids;
    for (auto it = closing; it != open_.end(); ++it) ids.push_back(it->request_id);
    open_.erase(closing, open_.end());
    for (const auto& id : ids) settle(id);
}

void PermissionHold::settle(const std::string& request_id) {
    settling_.push_back(request_id);
    after_(kPermissionSettleMs, [weak = weak_from_this(), request_id] {
        const auto self = weak.lock();
        if (!self) return;
        std::erase(self->settling_, request_id);
        self->gate_->resolve_question(gate_id(request_id));
    });
}

void PermissionHold::answered() {
    if (open_.empty()) return;
    const std::string oldest = open_.front().request_id;
    answered_request(oldest);
}

void PermissionHold::answered_request(const std::string& request_id) {
    close([&](const Open& item) { return item.request_id == request_id; });
}

void PermissionHold::note_tool_result(const std::string& tool_use_id) {
    finished_.push_back(tool_use_id);
    if (finished_.size() > kFinishedTools) finished_.pop_front();
    close([&](const Open& item) { return !item.tool_use_id || *item.tool_use_id == tool_use_id; });
}

void PermissionHold::note_idle() {
    close([](const Open&) { return true; });
}

void PermissionHold::note_local_keys(std::string_view keys) {
    if (keys == "\r") answered();
}

}  // namespace lictor
