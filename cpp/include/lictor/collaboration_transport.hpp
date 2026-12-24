// Domain: session-coordination
#pragma once
// src/collaboration-transport.ts: Cc is the authority for delegation
// relationships and message delivery. AbortSignal becomes AbortFlag: a fetch
// in flight cannot be cancelled, so an abort is checked before and after each
// request and turns it into the same rejection a cancelled fetch() gave.
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

// AbortController / AbortSignal (shared flag).
// Thread-safety: thread-safe
class AbortFlag {
public:
    AbortFlag() : f_(std::make_shared<std::atomic<bool>>(false)) {}
    void abort() const { f_->store(true); }
    bool aborted() const { return f_->load(); }

private:
    std::shared_ptr<std::atomic<bool>> f_;
};

struct CollaborationRun {
    std::string id;
    std::optional<std::string> parent_session_id;
    std::optional<std::string> child_session_id;
    std::string status;
    std::string call_name;
};
// {id, status, call_name, parent_session_id, child_session_id} (parseRun's key order).
Json collaboration_run_json(const CollaborationRun& run);

class CollaborationError : public std::runtime_error {
public:
    CollaborationError(int status, const std::string& message) : std::runtime_error(message), status_(status) {}
    int status() const { return status_; }

private:
    int status_;
};

struct CollaborationList {
    std::vector<CollaborationRun> runs;
    double limit = 0;
};
struct CollaborationObservation {
    std::string status;
    std::vector<Json> messages;
};

class CollaborationTransport {
public:
    virtual ~CollaborationTransport() = default;
    virtual CollaborationList list(const std::string& parent, const AbortFlag& signal) = 0;
    virtual CollaborationRun run(const std::string& id, const AbortFlag& signal) = 0;
    virtual CollaborationObservation observe(const std::string& peer, const AbortFlag& signal) = 0;
    virtual Json send(const std::string& path, const Json& body, const AbortFlag& signal) = 0;
};

// fetch replacement (tests inject one). Throws http::NetworkError on network failure.
using CollaborationFetch = std::function<http::Response(const std::string& url, const http::Request& req)>;

std::shared_ptr<CollaborationTransport> create_collaboration_transport(std::string base_url,
                                                                        CollaborationFetch fetch_fn = {},
                                                                        http::HeaderProvider get_headers = {});

}  // namespace lictor
