// Domain: codex-runtime-bridge
// src/codex-transcript-successor.ts
#include "lictor/codex_transcript_successor.hpp"

#include <algorithm>

#include "lictor/jsutil.hpp"
#include "lictor/provider.hpp"

namespace lictor {

namespace {

std::optional<OwnedCodexConversation> owned_conversation(const CodexTranscriptCandidate& candidate,
                                                         const std::string& originator) {
    if (!candidate.first_line || candidate.first_line->empty()) return std::nullopt;
    const auto record = js::parse(*candidate.first_line);
    if (!record) return std::nullopt;  // A partially written metadata line is retried on the next discovery.
    if (!record->is_object()) return std::nullopt;
    const Json* type = record->find("type");
    if (!type || !type->is_string() || type->as_string() != "session_meta") return std::nullopt;
    const Json* meta = record->find("payload");
    if (!meta || !meta->is_object()) return std::nullopt;
    const Json* orig = meta->find("originator");
    if (!orig || !orig->is_string() || orig->as_string() != originator) return std::nullopt;
    // payload.source: legacy string ("cli") or a variant object ({ cli: {...} }).
    std::vector<std::string> source_variants;
    if (const Json* source = meta->find("source")) {
        if (source->is_string()) {
            source_variants.push_back(source->as_string());
        } else if (source->is_object()) {
            for (const auto& [k, v] : source->members()) source_variants.push_back(k);
        }
    }
    const auto has = [&](const char* s) {
        return std::find(source_variants.begin(), source_variants.end(), s) != source_variants.end();
    };
    if (!has("cli") || has("subagent")) return std::nullopt;
    const Json* thread_source = meta->find("thread_source");
    if (thread_source && thread_source->is_string() && thread_source->as_string() == "subagent") return std::nullopt;
    const Json* parent = meta->find("parent_thread_id");
    if (parent && js::truthy(*parent)) return std::nullopt;
    const Json* sid = meta->find("session_id");
    if (!sid || sid->is_null()) sid = meta->find("id");
    const auto started_at = codex_transcript_meta_started_at(*candidate.first_line);
    if (!sid || !sid->is_string() || sid->as_string().empty() || !started_at) return std::nullopt;
    return OwnedCodexConversation{candidate.path, sid->as_string(), *started_at};
}

}  // namespace

std::optional<OwnedCodexConversation> find_codex_transcript_successor(
    const CodexTranscriptCandidate& current, const std::vector<CodexTranscriptCandidate>& candidates,
    const std::string& owner, const std::optional<std::string>& expected_originator) {
    // Custom/shared originators are not proof of ownership across session IDs.
    if (owner.empty() || expected_originator != "lictor:" + owner) return std::nullopt;
    const auto previous = owned_conversation(current, *expected_originator);
    if (!previous) return std::nullopt;
    std::vector<OwnedCodexConversation> newer;
    for (const auto& candidate : candidates) {
        auto owned = owned_conversation(candidate, *expected_originator);
        if (owned && owned->session_id != previous->session_id && owned->started_at > previous->started_at)
            newer.push_back(std::move(*owned));
    }
    std::stable_sort(newer.begin(), newer.end(),
                     [](const auto& a, const auto& b) { return b.started_at < a.started_at; });
    if (newer.empty()) return std::nullopt;
    // Equal creation times are ambiguous. File modification times cannot resolve ownership.
    if (newer.size() > 1 && newer[1].started_at == newer[0].started_at) return std::nullopt;
    return newer[0];
}

}  // namespace lictor
