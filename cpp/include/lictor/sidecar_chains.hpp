// Domain: session-coordination
#pragma once
// Work of the sidecar that answers step by step (spec/interface/sidecar-http-api.md). A request that
// carries `ctx` gets the envelope of a chain; the same request without it is answered as before.
// Everything here is called under the js lock.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <portus/chain_host.hpp>
#include <portus/chain_json.hpp>

#include "lictor/rt.hpp"

namespace lictor {

class SidecarChains;

// The steps of one chain, as the work moves them. A step that is over is left as it is, and nothing
// happens once the chain itself is over: its time limit may pass while the work goes on.
class ChainRun {
public:
    static constexpr const char* kRoot = "1";

    // Returns the step's id. `after` is the id of the sibling to wait for, or "".
    std::string add(const std::string& name, const std::string& after = "", bool required = true, const std::string& parent = kRoot);
    void start(const std::string& step);
    void done(const std::string& step, std::optional<portus::Json> result = std::nullopt,
              portus::UnitEffect effect = portus::UnitEffect::committed);
    // `result` keeps what an error kind cannot say (a step's error has no text).
    void fail(const std::string& step, const std::string& kind, bool retryable, portus::UnitEffect effect,
              std::optional<portus::Json> result = std::nullopt);
    // The chain's own answer. The chain ends with it, or fails when a required step has failed.
    void finish(portus::Json data);
    void finish_failed(const std::string& kind, portus::Json data);

private:
    friend class SidecarChains;
    ChainRun(std::shared_ptr<SidecarChains> chains, portus::ChainKey key) : chains_(std::move(chains)), key_(std::move(key)) {}
    void change(const std::function<void(portus::ChainTree&, std::int64_t)>& with);

    std::shared_ptr<SidecarChains> chains_;
    portus::ChainKey key_;
};

struct ChainWork {
    std::uint16_t number = 0;  // tells the sidecar's operations apart; never sent
    std::string name;          // of the chain's root
    std::int64_t timeout_ms = 0;
    std::size_t steps = 1;  // the steps `run` always adds
    std::size_t depth = 2;
    std::function<void(ChainRun&)> run;  // on a thread of its own; blocks as long as it needs
};

class SidecarChains : public std::enable_shared_from_this<SidecarChains> {
public:
    static std::shared_ptr<SidecarChains> create() { return std::shared_ptr<SidecarChains>(new SidecarChains()); }

    static bool asked_for(const portus::Json& body);
    // Runs the work unless the same request is known, and waits as long as the request allows.
    // One piece of work of each kind at a time.
    portus::ChainHttpAnswer begin(const std::string& body, ChainWork work);
    portus::ChainHttpAnswer read(std::string_view chain, std::string_view call, std::string_view query);
    portus::ChainHttpAnswer cancel(std::string_view chain, std::string_view call, std::string_view body);
    // Everyone who still waits is told that the sidecar is gone.
    void close();

private:
    friend class ChainRun;
    using Answer = rt::Deferred<portus::ChainHttpAnswer>;

    SidecarChains();
    std::uint64_t open(Answer& answer);
    void deliver(portus::ChainHostOutput& out);

    portus::ChainHost host_;
    std::map<std::uint64_t, Answer> waiting_;
    std::map<std::uint16_t, portus::ChainKey> running_;  // by ChainWork::number
    std::uint64_t last_request_ = 0;
    std::optional<rt::TimerId> timer_;
    bool closed_ = false;
};

}  // namespace lictor
