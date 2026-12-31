// Domain: session-coordination
#pragma once
// src/concordia-session.ts: register / unregister with Concordia and fetch the Discord channels.
#include <memory>
#include <optional>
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
    std::optional<std::string> owner_stamp;  // sent only without an enrollment; never log it
};

std::shared_ptr<ConcordiaSlot> try_register_concordia(const Meta& meta, const ProviderConfig& provider,
                                                      const ProviderRuntimeMetadata& runtime_metadata,
                                                      const ConcordiaRegistrationExtras& extras = {});

void poll_discord_channels(SidecarContext& ctx, ConcordiaClient& client, const std::string& session_id);

}  // namespace lictor
