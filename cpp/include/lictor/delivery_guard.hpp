// Domain: session-coordination
#pragma once
#include <functional>
#include <optional>
#include <string>
#include "lictor/jsutil.hpp"

namespace lictor {

// A trusted adapter must check the CURRENT provider conversation and authorization
// independently of the event. Never build a permit by copying the delivery.
struct DeliveryPermit {
    std::string session, owner, provider, project, conversation, delivery, text, source;
    bool direct_unavailable = false;
    bool authorized = false;
};

enum class DeliveryDecision { reserved, duplicate, conflict, denied, unavailable };

struct DeliveryGuard {
    // Private durable store provisioned by the adapter, never a path from an event.
    std::string ledger;
    std::function<std::optional<DeliveryPermit>(const std::string &delivery_id)> lookup;
    DeliveryDecision reserve(const std::string &session, const std::string &provider, const Json &event) const noexcept;
};

// Provision only once, before enabling an adapter. Consumption never creates a missing ledger.
bool initialize_delivery_ledger(const std::string &path);

} // namespace lictor
