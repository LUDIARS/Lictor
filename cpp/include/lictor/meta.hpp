// Domain: session-coordination
#pragma once
// src/meta.ts
#include <optional>
#include <string>

#include "lictor/concordia_types.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

struct Meta {
    long long lictor_pid = 0;
    long long parent_pid = 0;
    std::string cwd;
    std::string start_iso;
    std::string hostname;
    std::string platform;  // process.platform ("win32" / "linux" / "darwin")
    std::optional<std::string> wt_session;
    std::optional<std::string> term_program;
    std::optional<std::string> term;
    std::optional<std::string> provider;
    std::optional<std::string> session_id;
    std::optional<Json> persona;  // ConcordiaPersona
    std::optional<std::string> role_label;
    std::optional<DiscordChannels> discord;
    Json to_json() const;
};

Meta gather_base_meta();
inline Meta gather_meta() { return gather_base_meta(); }
// process.platform
const char* node_platform();

}  // namespace lictor
