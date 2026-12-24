// Domain: session-coordination
#include "lictor/concordia_types.hpp"

namespace lictor {

Json json_opt_string(const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); }

Json json_string_array(const std::vector<std::string>& v) {
    Json::Array a;
    for (const auto& s : v) a.emplace_back(s);
    return Json(std::move(a));
}

Json ConcordiaSessionRegister::to_json() const {
    Json o = Json::object();
    o.set("id", id);
    o.set("provider", provider);
    o.set("repo_path", repo_path);
    o.set("repo_origin", json_opt_string(repo_origin));
    o.set("host", host);
    if (branch) o.set("branch", json_opt_string(*branch));
    if (transcript_path) o.set("transcript_path", json_opt_string(*transcript_path));
    if (metadata) o.set("metadata", *metadata);
    return o;
}

Json ConcordiaChatPayload::to_json() const {
    Json o = Json::object();
    o.set("channel", channel);
    o.set("text", text);
    o.set("author_label", author_label);
    if (session_id) o.set("session_id", *session_id);
    if (scope) o.set("scope", *scope);
    if (in_reply_to) o.set("in_reply_to", *in_reply_to);
    if (discord_channel_id) o.set("discord_channel_id", *discord_channel_id);
    if (attachment_paths) o.set("attachment_paths", json_string_array(*attachment_paths));
    return o;
}

Json DiscordChannels::to_json() const {
    Json o = Json::object();
    o.set("ok", ok);
    o.set("session_channel_id", json_opt_string(session_channel_id));
    if (session_channel_status) o.set("session_channel_status", json_opt_string(*session_channel_status));
    Json m = Json::object();
    m.set("chitchat", json_opt_string(meta_channels.chitchat));
    m.set("consultation", json_opt_string(meta_channels.consultation));
    m.set("houkoku", json_opt_string(meta_channels.houkoku));
    m.set("system", json_opt_string(meta_channels.system));
    o.set("meta_channels", std::move(m));
    return o;
}

namespace {
std::optional<std::string> str_or_null(const Json& o, std::string_view k) {
    if (!o.is_object()) return std::nullopt;
    const Json* v = o.find(k);
    if (v && v->is_string()) return v->as_string();
    return std::nullopt;
}
}  // namespace

DiscordChannels DiscordChannels::from_json(const Json& v) {
    DiscordChannels d;
    if (!v.is_object()) return d;
    if (const Json* ok = v.find("ok"); ok && ok->is_bool()) d.ok = ok->as_bool();
    d.session_channel_id = str_or_null(v, "session_channel_id");
    if (v.find("session_channel_status")) d.session_channel_status = str_or_null(v, "session_channel_status");
    if (const Json* m = v.find("meta_channels"); m && m->is_object()) {
        d.meta_channels.chitchat = str_or_null(*m, "chitchat");
        d.meta_channels.consultation = str_or_null(*m, "consultation");
        d.meta_channels.houkoku = str_or_null(*m, "houkoku");
        d.meta_channels.system = str_or_null(*m, "system");
    }
    return d;
}

Json ConcordiaEventPayload::to_json() const {
    Json o = Json::object();
    o.set("kind", kind);
    if (payload) o.set("payload", *payload);
    if (ts) o.set("ts", *ts);
    return o;
}

Json ConcordiaInquiryPayload::to_json() const {
    Json o = Json::object();
    o.set("session_id", session_id);
    o.set("category", category);
    o.set("context", context);
    return o;
}

Json SessionPatch::to_json() const {
    Json o = Json::object();
    if (current_task) o.set("current_task", *current_task);
    if (branch) o.set("branch", *branch);
    if (repo_path) o.set("repo_path", *repo_path);
    if (repo_origin) o.set("repo_origin", json_opt_string(*repo_origin));
    if (transcript_path) o.set("transcript_path", json_opt_string(*transcript_path));
    if (active_repos) o.set("active_repos", json_string_array(*active_repos));
    if (metadata) o.set("metadata", *metadata);
    return o;
}

}  // namespace lictor
