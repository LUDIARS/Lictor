// Domain: session-coordination
#pragma once
// src/concordia-types.ts: the subset of Concordia API shapes Lictor uses.
// Responses stay as Json (Concordia may add fields); the structs below are
// the request bodies Lictor builds, serialized in the TS key order.
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct ConcordiaSessionRegister {
    std::string id;
    std::string provider;
    std::string repo_path;
    std::optional<std::string> repo_origin;  // always sent (null when unknown)
    std::string host;
    std::optional<std::optional<std::string>> branch;           // outer nullopt: key omitted
    std::optional<std::optional<std::string>> transcript_path;  // outer nullopt: key omitted
    std::optional<Json> metadata;                               // object
    Json to_json() const;
};

// ConcordiaPersona / ConcordiaSessionResponse / ConcordiaConflictsResponse /
// PendingTask / DeleteSessionResponse are carried as Json.
using ConcordiaPersona = Json;

struct ConcordiaChatPayload {
    std::string channel;
    std::string text;
    std::string author_label;
    std::optional<std::string> session_id;
    std::optional<std::string> scope;
    std::optional<double> in_reply_to;
    std::optional<std::string> discord_channel_id;
    std::optional<std::vector<std::string>> attachment_paths;
    Json to_json() const;
};

struct DiscordMetaChannels {
    std::optional<std::string> chitchat;
    std::optional<std::string> consultation;
    std::optional<std::string> houkoku;
    std::optional<std::string> system;
};

struct DiscordChannels {
    bool ok = false;
    std::optional<std::string> session_channel_id;
    std::optional<std::optional<std::string>> session_channel_status;
    DiscordMetaChannels meta_channels;
    Json to_json() const;
    // Lenient read of the Concordia response (missing fields -> null).
    static DiscordChannels from_json(const Json& v);
};

struct ConcordiaEventPayload {
    std::string kind;
    std::optional<Json> payload;
    std::optional<double> ts;
    Json to_json() const;
};

struct ConcordiaInquiryPayload {
    std::string session_id;
    std::string category = "タスク";
    std::string context;
    Json to_json() const;
};

struct PendingTasksResponse {
    std::vector<Json> tasks;
};

// PATCH body: every field optional; a present-but-null optional<optional<>> sends null.
struct SessionPatch {
    std::optional<std::string> current_task;
    std::optional<std::string> branch;
    std::optional<std::string> repo_path;
    std::optional<std::optional<std::string>> repo_origin;
    std::optional<std::optional<std::string>> transcript_path;
    std::optional<std::vector<std::string>> active_repos;
    std::optional<Json> metadata;
    Json to_json() const;
};

// Helpers shared by the *_json writers.
Json json_opt_string(const std::optional<std::string>& v);
Json json_string_array(std::span<const std::string> v);

}  // namespace lictor
