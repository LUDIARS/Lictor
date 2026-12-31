// Domain: session-coordination
#pragma once
// src/concordia-session.ts: register / unregister with Concordia and fetch the Discord channels.
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/meta.hpp"
#include "lictor/provider.hpp"
#include "lictor/provider_runtime_metadata.hpp"
#include "lictor/session_channel.hpp"
#include "lictor/sidecar_context.hpp"

namespace lictor {

struct ConcordiaSlot {
    std::shared_ptr<ConcordiaClient> client;
    std::string id;
    std::optional<std::string> enrollment;  // never log this value
    std::optional<Json> persona;
    std::optional<std::string> role_label;
    SessionChannel channel;
};

void unregister_concordia_session(const std::shared_ptr<ConcordiaSlot>& concordia);

struct ConcordiaRegistrationExtras {
    std::optional<std::string> transcript_path;
    std::optional<Json> metadata;  // object, merged last
    DeliveryGuard fallback{};
    // The caller is about to start a CLI: a launch ticket that the registry turns down then throws.
    bool starts_cli = false;
    std::optional<std::string> owner_stamp;  // sent only without an enrollment; never log it
};

// Thrown only when extras.starts_cli is set. The message is for the terminal and holds no ticket.
class LaunchTicketRefused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
// The registry answered, and turned down the ticket this process was launched with. No answer, no ticket,
// or a ticket inherited from a wrapped CLI around this process: false, and Lictor goes on alone.
bool launch_ticket_refused(const ConcordiaError& refusal, const proc::Env& env);

// nullptr when the registration fails, except as above.
std::shared_ptr<ConcordiaSlot> try_register_concordia(const Meta& meta, const ProviderConfig& provider,
                                                      const ProviderRuntimeMetadata& runtime_metadata,
                                                      const ConcordiaRegistrationExtras& extras = {});

void poll_discord_channels(SidecarContext& ctx, ConcordiaClient& client, const std::string& session_id);

}  // namespace lictor
