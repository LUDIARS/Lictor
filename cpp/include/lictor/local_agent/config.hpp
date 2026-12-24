// Domain: local-agent
#pragma once
// src/local-agent/config.ts: local LLM agent settings from the environment.
#include <functional>
#include <optional>
#include <string>

namespace lictor::local_agent {

struct LocalAgentConfig {
    std::string base_url;
    std::string model;
    std::string api_key;
    double max_tokens = 0;
    double timeout_ms = 0;
    std::string system;
    double context_tokens = 0;  // context window assumed for compaction (tokens)
    double compact_ratio = 0;   // compact past this share of context_tokens
    double keep_recent = 0;     // turns kept from the end on compaction
    std::string hooks_path;
    std::string sessions_dir;
    std::string session_id;
};

using EnvGet = std::function<std::optional<std::string>(const std::string&)>;

std::string default_sessions_dir();
// env defaults to process.env. The numeric settings always read process.env (as the TS did).
LocalAgentConfig load_local_agent_config(const EnvGet& env = {});

}  // namespace lictor::local_agent
