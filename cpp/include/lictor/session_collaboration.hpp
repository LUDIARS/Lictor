// Domain: session-coordination
#pragma once
// src/session-collaboration.ts: owns the local relationship view, not
// delegation execution or task completion. Create with std::make_shared (the
// background reconcile keeps the object alive like the TS promise chain did).
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "lictor/collaboration_transport.hpp"

namespace lictor {

class SessionCollaboration : public std::enable_shared_from_this<SessionCollaboration> {
public:
    SessionCollaboration(std::string own_id, std::optional<std::string> own_run_id,
                         std::shared_ptr<CollaborationTransport> transport, std::function<void(const std::string&)> notify);

    // {connected, synchronized, error, truncated, links: [{...run, peer}]}
    Json snapshot() const;
    void set_ready();
    void disconnected();
    void dispose();
    // Existing enrolled WS dispatches here; no extra connection per peer.
    void on_event(const Json& value);
    // Both throw CollaborationError. Return {accepted: true, delivery: "unconfirmed"}.
    Json message(const std::string& run_id, const std::string& text);
    Json answer(const std::string& run_id, double question_id, const std::variant<std::string, double>& answer);

private:
    struct PeerObservation {
        std::string session_id;
        std::optional<std::string> lifecycle;
        std::optional<std::string> progress;
        double message_id = 0;
        std::optional<double> question_id;
        std::string question_state = "unknown";
        std::optional<double> observed_at;
    };

    CollaborationRun authorized_run(const std::string& id);
    bool belongs(const CollaborationRun& run) const;
    std::optional<std::string> peer_id(const CollaborationRun& run) const;
    bool is_peer(const std::string& id) const;
    void apply(const CollaborationRun& run);
    void schedule();
    void reconcile();
    void flush_notice();
    const CollaborationRun* find_link(const std::string& id) const;
    void erase_link(const std::string& id);
    static Json peer_json(const PeerObservation& p);

    std::string own_id_;
    std::optional<std::string> own_run_id_;
    std::shared_ptr<CollaborationTransport> transport_;
    std::function<void(const std::string&)> notify_;
    AbortFlag controller_;
    std::vector<std::pair<std::string, CollaborationRun>> links_;  // Map: insertion order
    std::map<std::string, PeerObservation> peers_;
    std::vector<std::string> dirty_;  // Set: insertion order
    bool full_refresh_ = false;
    bool pending_ = false;
    bool connected_ = false;
    bool ready_ = false;
    bool notice_pending_ = false;
    std::optional<std::string> error_;
    bool truncated_ = false;
    std::map<std::string, double> revisions_;
};

}  // namespace lictor
