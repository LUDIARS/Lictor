// Domain: context-injection
#include "lictor/handled_events.hpp"

#include <algorithm>
#include <portus/crypto.hpp>

#include "lictor/jsutil.hpp"

namespace lictor {

HandledEvents::Seen HandledEvents::inject(const std::string& delivery_id, const std::string& text,
                                          const std::optional<std::string>& source) {
    const std::string id = portus::sha256(delivery_id);  // an id of any length costs the same
    const std::string content = portus::sha256(js::stringify(Json::array({text, source ? Json(*source) : Json()})));
    const auto [known, added] = injects_.emplace(id, content);
    if (!added) return known->second == content ? Seen::repeated : Seen::conflicting;
    inject_order_.push_back(id);
    if (inject_order_.size() > kRemembered) {
        injects_.erase(inject_order_.front());
        inject_order_.pop_front();
    }
    return Seen::first;
}

bool HandledEvents::answer(double question_id) {
    if (std::ranges::find(answers_, question_id) != answers_.end()) return false;
    answers_.push_back(question_id);
    if (answers_.size() > kRemembered) answers_.pop_front();
    return true;
}

void HandledEvents::forget_answer(double question_id) { std::erase(answers_, question_id); }

}  // namespace lictor
