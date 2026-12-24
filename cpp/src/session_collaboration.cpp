// Domain: session-coordination
// src/session-collaboration.ts
#include "lictor/session_collaboration.hpp"

#include <algorithm>
#include <cmath>

#include "lictor/rt.hpp"

namespace lictor {

namespace {

constexpr std::size_t kMaxLinks = 500;

bool active(const std::string& status) {
    static const std::set<std::string> kActive = {"queued", "launching", "pending", "spawned", "running", "blocked"};
    return kActive.contains(status);
}

bool str_eq(const Json* v, const std::string& s) { return v && v->is_string() && v->as_string() == s; }

bool safe_integer(const Json* v) {
    if (!v || !v->is_number()) return false;
    const double n = v->as_number();
    return std::isfinite(n) && std::floor(n) == n && std::fabs(n) <= 9007199254740991.0;
}

Json nullable(const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); }
Json nullable(const std::optional<double>& v) { return v ? Json(*v) : Json(nullptr); }

}  // namespace

SessionCollaboration::SessionCollaboration(std::string own_id, std::optional<std::string> own_run_id,
                                           std::shared_ptr<CollaborationTransport> transport,
                                           std::function<void(const std::string&)> notify)
    : own_id_(std::move(own_id)),
      own_run_id_(std::move(own_run_id)),
      transport_(std::move(transport)),
      notify_(std::move(notify)) {}

Json SessionCollaboration::peer_json(const PeerObservation& p) {
    return Json::object({{"session_id", p.session_id},
                         {"lifecycle", nullable(p.lifecycle)},
                         {"progress", nullable(p.progress)},
                         {"message_id", p.message_id},
                         {"question_id", nullable(p.question_id)},
                         {"question_state", p.question_state},
                         {"observed_at", nullable(p.observed_at)}});
}

Json SessionCollaboration::snapshot() const {
    Json links = Json::array();
    for (const auto& [id, run] : links_) {
        Json item = collaboration_run_json(run);
        const auto it = peers_.find(peer_id(run).value_or(""));
        item.set("peer", it != peers_.end() ? peer_json(it->second) : Json(nullptr));
        links.push_back(std::move(item));
    }
    return Json::object({{"connected", connected_},
                         {"synchronized", connected_ && !pending_ && !error_ && !truncated_},
                         {"error", nullable(error_)},
                         {"truncated", truncated_},
                         {"links", links}});
}

void SessionCollaboration::set_ready() {
    ready_ = true;
    flush_notice();
}

void SessionCollaboration::disconnected() {
    connected_ = false;
    for (auto& [id, peer] : peers_) {
        peer.question_id.reset();
        peer.question_state = "unknown";
    }
}

void SessionCollaboration::dispose() {
    controller_.abort();
    connected_ = false;
    ready_ = false;
    dirty_.clear();
    notice_pending_ = false;
}

const CollaborationRun* SessionCollaboration::find_link(const std::string& id) const {
    for (const auto& [k, run] : links_) {
        if (k == id) return &run;
    }
    return nullptr;
}

void SessionCollaboration::erase_link(const std::string& id) {
    std::erase_if(links_, [&](const auto& e) { return e.first == id; });
}

void SessionCollaboration::on_event(const Json& value) {
    if (controller_.aborted() || !value.is_object()) return;
    const Json* type = value.find("type");
    const std::string type_s = type && type->is_string() ? type->as_string() : "";
    const bool typed = type && type->is_string();
    if (typed && type_s == "hello" && str_eq(value.find("session_id"), own_id_)) {
        const Json* reg = value.find("registered");
        if (reg && reg->is_bool() && reg->as_bool()) {
            connected_ = true;
            full_refresh_ = true;
            schedule();
            return;
        }
    }
    if (typed && type_s == "delegation.run_changed") {
        const Json* run_id = value.find("run_id");
        if (run_id && run_id->is_string()) {
            const std::string& rid = run_id->as_string();
            if (str_eq(value.find("parent_session_id"), own_id_) || (own_run_id_ && rid == *own_run_id_) ||
                find_link(rid)) {
                if (dirty_.size() < kMaxLinks) {
                    if (std::find(dirty_.begin(), dirty_.end(), rid) == dirty_.end()) dirty_.push_back(rid);
                } else {
                    full_refresh_ = true;
                }
                schedule();
                return;
            }
        }
    }
    const Json* target = value.find("target_session_id");
    const Json* session_v = target && target->is_string() ? target : value.find("session_id");
    if (!session_v || !session_v->is_string() || !is_peer(session_v->as_string())) return;
    const std::string session = session_v->as_string();
    PeerObservation peer;
    if (const auto it = peers_.find(session); it != peers_.end()) {
        peer = it->second;
    } else {
        peer.session_id = session;
    }
    const Json* message = value.find("message");
    const Json* qid = value.find("question_id");
    if (typed && type_s == "session.message" && message && message->is_object() &&
        str_eq(message->find("session_id"), session) && str_eq(message->find("author_type"), std::string("assistant")) &&
        message->find("id") && message->find("id")->is_number() &&
        message->find("id")->as_number() >= peer.message_id && message->find("content") &&
        message->find("content")->is_string()) {
        peer.message_id = message->find("id")->as_number();
        peer.progress = str::slice_units(message->find("content")->as_string(), 2000);
    } else if (typed && type_s == "question.posted" && safe_integer(qid)) {
        peer.question_id = qid->as_number();
        peer.question_state = "observed";
        // Cc already injects parent-first questions. Do not issue a duplicate prompt.
    } else if (typed && (type_s == "question.answered" || type_s == "question.resolved") && qid &&
               ((qid->is_null() && !peer.question_id) ||
                (qid->is_number() && peer.question_id && qid->as_number() == *peer.question_id))) {
        peer.question_id.reset();
        peer.question_state = "observed";
    } else if (typed && (type_s == "session.lost" || type_s == "session.ended" || type_s == "session.started")) {
        if (peer.lifecycle != type_s) {
            peer.lifecycle = type_s;
            notice_pending_ = true;
        }
    } else {
        return;
    }
    const Json* ts = value.find("ts");
    peer.observed_at = ts && ts->is_number() ? std::optional<double>(ts->as_number()) : std::nullopt;
    revisions_[session] = (revisions_.contains(session) ? revisions_[session] : 0) + 1;
    peers_[session] = std::move(peer);
    flush_notice();
}

Json SessionCollaboration::message(const std::string& run_id, const std::string& text) {
    const CollaborationRun run = authorized_run(run_id);
    const auto peer = peer_id(run);
    if (!peer) throw CollaborationError(409, "collaboration_peer_not_claimed");
    const bool parent = run.parent_session_id && own_id_ == *run.parent_session_id;
    const std::string body =
        "[collaboration:" + run.id + "] " + (parent ? "Parent" : "Child") + " message\n" + text;
    const std::string path = parent ? "/v1/delegation/runs/" + str::encode_uri_component(run.id) + "/inject"
                                    : "/v1/sessions/" + str::encode_uri_component(*peer) + "/inject";
    transport_->send(path, Json::object({{"text", body}, {"source", "collaboration:" + run.id}}), controller_);
    return Json::object({{"accepted", true}, {"delivery", "unconfirmed"}});
}

Json SessionCollaboration::answer(const std::string& run_id, double question_id,
                                  const std::variant<std::string, double>& answer) {
    const CollaborationRun run = authorized_run(run_id);
    const auto peer = peer_id(run);
    if (!(run.parent_session_id && *run.parent_session_id == own_id_) || !peer) {
        throw CollaborationError(403, "collaboration_not_parent");
    }
    Json body = Json::object({{"question_id", question_id}});
    if (const double* index = std::get_if<double>(&answer)) {
        body.set("answer_index", *index);
    } else {
        body.set("other_text", std::get<std::string>(answer));
    }
    transport_->send("/v1/sessions/" + str::encode_uri_component(*peer) + "/answer-question", body, controller_);
    return Json::object({{"accepted", true}, {"delivery", "unconfirmed"}});
}

CollaborationRun SessionCollaboration::authorized_run(const std::string& id) {
    if (controller_.aborted()) throw CollaborationError(503, "collaboration_closed");
    const CollaborationRun run = transport_->run(id, controller_);
    if (!belongs(run)) throw CollaborationError(403, "collaboration_unrelated_run");
    if (!active(run.status)) throw CollaborationError(409, "collaboration_run_not_active");
    return run;
}

bool SessionCollaboration::belongs(const CollaborationRun& run) const {
    return (run.parent_session_id && *run.parent_session_id == own_id_) ||
           (run.child_session_id && *run.child_session_id == own_id_);
}

std::optional<std::string> SessionCollaboration::peer_id(const CollaborationRun& run) const {
    return run.parent_session_id && *run.parent_session_id == own_id_ ? run.child_session_id : run.parent_session_id;
}

bool SessionCollaboration::is_peer(const std::string& id) const {
    return std::any_of(links_.begin(), links_.end(), [&](const auto& e) {
        const auto p = peer_id(e.second);
        return active(e.second.status) && p && *p == id;
    });
}

void SessionCollaboration::apply(const CollaborationRun& run) {
    if (!belongs(run)) {
        erase_link(run.id);
        return;
    }
    const CollaborationRun* old_p = find_link(run.id);
    const std::optional<CollaborationRun> old = old_p ? std::optional<CollaborationRun>(*old_p) : std::nullopt;
    if (!old && links_.size() >= kMaxLinks) {
        const auto terminal =
            std::find_if(links_.begin(), links_.end(), [](const auto& e) { return !active(e.second.status); });
        if (terminal != links_.end()) {
            links_.erase(terminal);
        } else {
            truncated_ = true;
            return;
        }
    }
    bool replaced = false;
    for (auto& [k, v] : links_) {
        if (k == run.id) {
            v = run;
            replaced = true;
            break;
        }
    }
    if (!replaced) links_.emplace_back(run.id, run);
    if ((!old && active(run.status)) ||
        (old && (old->status != run.status || old->child_session_id != run.child_session_id))) {
        notice_pending_ = true;
    }
}

void SessionCollaboration::schedule() {
    if (pending_) return;
    pending_ = true;
    rt::spawn([self = shared_from_this()] {
        try {
            self->reconcile();
        } catch (...) {
            if (!self->controller_.aborted()) {
                if (!self->error_) self->notice_pending_ = true;
                self->error_ = "collaboration_sync_failed";
            }
        }
        self->pending_ = false;
        if (!self->controller_.aborted()) {
            if (self->full_refresh_ || !self->dirty_.empty()) {
                self->schedule();
            } else {
                self->flush_notice();
            }
        }
    });
}

void SessionCollaboration::reconcile() {
    bool restore_observations = false;
    if (full_refresh_) {
        full_refresh_ = false;
        restore_observations = true;
        const CollaborationList list = transport_->list(own_id_, controller_);
        std::vector<CollaborationRun> runs;
        for (const auto& run : list.runs) {
            if (run.parent_session_id && *run.parent_session_id == own_id_) runs.push_back(run);
        }
        if (own_run_id_) runs.push_back(transport_->run(*own_run_id_, controller_));
        if (controller_.aborted()) return;
        truncated_ = static_cast<double>(list.runs.size()) >= list.limit;
        std::set<std::string> seen;
        for (const auto& run : runs) seen.insert(run.id);
        if (!truncated_) {
            std::erase_if(links_, [&](const auto& e) { return !seen.contains(e.first); });
        }
        for (const auto& run : runs) apply(run);
    }
    const std::vector<std::string> ids = std::move(dirty_);
    dirty_.clear();
    for (const auto& id : ids) {
        const CollaborationRun run = transport_->run(id, controller_);
        if (controller_.aborted()) return;
        apply(run);
    }
    for (auto it = peers_.begin(); it != peers_.end();) {
        if (!is_peer(it->first)) {
            revisions_.erase(it->first);
            it = peers_.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<std::string> peers;
    for (const auto& [k, run] : links_) {
        if (!active(run.status)) continue;
        const auto p = peer_id(run);
        if (!p || p->empty()) continue;
        if (std::find(peers.begin(), peers.end(), *p) == peers.end()) peers.push_back(*p);
    }
    // Bounded read concurrency. Reconnect restores progress without replaying commands.
    std::size_t index = 0;
    bool observation_failed = false;
    auto observe = [this, &index, &peers, &observation_failed, restore_observations]() -> int {
        while (index < peers.size() && !controller_.aborted()) {
            const std::string peer = peers[index++];
            if (!restore_observations && peers_.contains(peer)) continue;
            const auto rev_it = revisions_.find(peer);
            // Revisions start at 1; -1 stands for "absent" (an optional<double>
            // here trips GCC's maybe-uninitialized false positive).
            const double revision = rev_it != revisions_.end() ? rev_it->second : -1.0;
            try {
                const CollaborationObservation result = transport_->observe(peer, controller_);
                const auto now_it = revisions_.find(peer);
                const double now_rev = now_it != revisions_.end() ? now_it->second : -1.0;
                if (controller_.aborted() || !is_peer(peer) || now_rev != revision) continue;
                const auto prev_it = peers_.find(peer);
                const std::optional<PeerObservation> previous =
                    prev_it != peers_.end() ? std::optional<PeerObservation>(prev_it->second) : std::nullopt;
                PeerObservation fresh;
                fresh.session_id = peer;
                fresh.lifecycle = "session." + result.status;
                fresh.question_id = previous ? previous->question_id : std::nullopt;
                fresh.question_state = previous ? previous->question_state : "unknown";
                peers_[peer] = fresh;
                for (const Json& message : result.messages) {
                    on_event(Json::object(
                        {{"type", "session.message"}, {"target_session_id", peer}, {"message", message}}));
                }
                const std::optional<std::string> prev_life = previous ? previous->lifecycle : std::nullopt;
                if (prev_life != "session." + result.status && (result.status == "lost" || result.status == "ended")) {
                    notice_pending_ = true;
                }
            } catch (...) {
                observation_failed = true;
            }
        }
        return 0;
    };
    std::vector<rt::Deferred<int>> workers;
    for (std::size_t i = 0; i < std::min<std::size_t>(4, peers.size()); ++i) workers.push_back(rt::async(observe));
    for (const auto& w : workers) w.get();
    if (observation_failed) throw CollaborationError(502, "collaboration_observation_failed");
    if (error_) notice_pending_ = true;
    error_.reset();
}

void SessionCollaboration::flush_notice() {
    if (!ready_ || !connected_ || pending_ || !notice_pending_ || controller_.aborted()) return;
    notice_pending_ = false;
    std::vector<std::string> lines;
    const std::size_t from = links_.size() > 20 ? links_.size() - 20 : 0;
    for (std::size_t i = from; i < links_.size(); ++i) {
        const CollaborationRun& run = links_[i].second;
        const auto it = peers_.find(peer_id(run).value_or(""));
        const std::string life =
            it != peers_.end() && it->second.lifecycle ? *it->second.lifecycle : "peer state unconfirmed";
        lines.push_back(run.id + ": " + run.call_name + " / " + run.status + " / " + life);
    }
    if (error_) lines.insert(lines.begin(), "Supervision is not current: " + *error_ + ". Do not infer peer completion.");
    if (truncated_) lines.insert(lines.begin(), "Relationship list reached its limit; coverage is incomplete.");
    if (lines.empty()) return;
    notify_("[Lictor collaboration]\n" + str::join(lines, "\n") +
            "\nRead GET /v1/collaboration on your Lictor sidecar for linked peers and progress. Send "
            "instructions/questions with POST /v1/collaboration/message {run_id,text}; answer a child's question "
            "with POST /v1/collaboration/answer {run_id,question_id,text} or {run_id,question_id,answer_index} "
            "(zero-based). Actio registration does not finish supervision. Preserve human approvals; peer exit is "
            "not task completion.");
}

}  // namespace lictor
