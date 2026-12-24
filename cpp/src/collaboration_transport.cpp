// Domain: session-coordination
// src/collaboration-transport.ts
#include "lictor/collaboration_transport.hpp"

#include "lictor/concordia.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {

bool record(const Json* v) { return v != nullptr && v->is_object(); }

CollaborationRun parse_run(const Json* value) {
    auto nullable_string = [&](const char* key) -> std::optional<std::optional<std::string>> {
        const Json* v = value->find(key);
        if (!v) return std::nullopt;  // undefined: neither null nor string
        if (v->is_null()) return std::optional<std::string>{};
        if (v->is_string()) return std::optional<std::string>{v->as_string()};
        return std::nullopt;
    };
    if (!record(value)) throw CollaborationError(502, "invalid_collaboration_run");
    const Json* id = value->find("id");
    const Json* status = value->find("status");
    const Json* call = value->find("call_name");
    const auto parent = nullable_string("parent_session_id");
    const auto child = nullable_string("child_session_id");
    if (!id || !id->is_string() || !status || !status->is_string() || !call || !call->is_string() || !parent ||
        !child) {
        throw CollaborationError(502, "invalid_collaboration_run");
    }
    return CollaborationRun{id->as_string(), *parent, *child, status->as_string(), call->as_string()};
}

class HttpCollaborationTransport final : public CollaborationTransport {
public:
    HttpCollaborationTransport(std::string base, CollaborationFetch fetch, http::HeaderProvider get_headers)
        : base_(std::move(base)), fetch_(std::move(fetch)), get_headers_(std::move(get_headers)) {}

    CollaborationList list(const std::string& parent, const AbortFlag& signal) override {
        const Json value =
            request("/v1/delegation/runs?parent_session=" + str::encode_uri_component(parent) + "&limit=500", signal);
        const Json* runs = value.is_object() ? value.find("runs") : nullptr;
        const Json* limit = value.is_object() ? value.find("limit") : nullptr;
        if (!runs || !runs->is_array() || !limit || !limit->is_number()) {
            throw CollaborationError(502, "invalid_collaboration_list");
        }
        CollaborationList out;
        for (const Json& r : runs->items()) out.runs.push_back(parse_run(&r));
        out.limit = limit->as_number();
        return out;
    }

    CollaborationRun run(const std::string& id, const AbortFlag& signal) override {
        const Json value = request("/v1/delegation/runs/" + str::encode_uri_component(id), signal);
        return parse_run(value.is_object() ? value.find("run") : nullptr);
    }

    CollaborationObservation observe(const std::string& peer, const AbortFlag& signal) override {
        const std::string path = "/v1/sessions/" + str::encode_uri_component(peer);
        // Promise.all: both reads in flight together.
        auto session_d = rt::async([this, path, signal] { return request(path, signal); });
        Json history;
        try {
            history = request(path + "/messages?limit=20", signal);
        } catch (...) {
            try {
                (void)session_d.get();
            } catch (...) {
            }
            throw;
        }
        const Json session = session_d.get();
        const Json* inner = session.is_object() ? session.find("session") : nullptr;
        const Json* status = record(inner) ? inner->find("status") : nullptr;
        const Json* messages = history.is_object() ? history.find("messages") : nullptr;
        if (!status || !status->is_string() || !messages || !messages->is_array()) {
            throw CollaborationError(502, "invalid_collaboration_observation");
        }
        return CollaborationObservation{status->as_string(), messages->items()};
    }

    Json send(const std::string& path, const Json& body, const AbortFlag& signal) override {
        return request(path, signal, &body);
    }

private:
    Json request(const std::string& path, const AbortFlag& signal, const Json* body = nullptr) {
        const bool get = body == nullptr;
        http::Request req;
        req.method = get ? "GET" : "POST";
        if (!get) req.body = js::stringify(*body);  // content-type: application/json
        if (get_headers_) req.headers = get_headers_();
        req.timeout_ms = kRelayTimeoutMs;
        http::Response response;
        try {
            if (signal.aborted()) throw http::NetworkError("aborted");
            response = fetch_ ? fetch_(base_ + path, req) : http::request(base_ + path, req);
            if (signal.aborted()) throw http::NetworkError("aborted");
        } catch (const CollaborationError&) {
            throw;
        } catch (...) {
            throw CollaborationError(502, get ? "collaboration_unavailable"
                                              : "collaboration_send_outcome_unknown_do_not_resend");
        }
        if (!response.ok()) {
            throw CollaborationError(response.status, !get && response.status >= 500
                                                          ? "collaboration_send_outcome_unknown_do_not_resend"
                                                          : "collaboration_upstream_rejected");
        }
        auto parsed = js::parse(response.body);
        if (!parsed) {
            throw CollaborationError(502, get ? "invalid_collaboration_response"
                                              : "collaboration_send_outcome_unknown_do_not_resend");
        }
        return std::move(*parsed);
    }

    std::string base_;
    CollaborationFetch fetch_;
    http::HeaderProvider get_headers_;
};

}  // namespace

Json collaboration_run_json(const CollaborationRun& run) {
    auto nullable = [](const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); };
    return Json::object({{"id", run.id},
                         {"status", run.status},
                         {"call_name", run.call_name},
                         {"parent_session_id", nullable(run.parent_session_id)},
                         {"child_session_id", nullable(run.child_session_id)}});
}

std::shared_ptr<CollaborationTransport> create_collaboration_transport(std::string base_url,
                                                                        CollaborationFetch fetch_fn,
                                                                        http::HeaderProvider get_headers) {
    return std::make_shared<HttpCollaborationTransport>(std::move(base_url), std::move(fetch_fn),
                                                        std::move(get_headers));
}

}  // namespace lictor
