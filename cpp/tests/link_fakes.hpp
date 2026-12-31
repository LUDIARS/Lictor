// Domain: test-support
#pragma once
// An authority and a session registry over real connections, with keys made on the spot. The
// authority plays the three service-link operations of LUDIARS/Cernere that a caller needs.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <celeritas/node.hpp>
#include <portus/json.hpp>

namespace lictor::tests {

struct Keys {
    std::string certificate;
    std::string private_key;  // never saved outside a test's own folder
    std::string fingerprint;
};
Keys make_keys();

class FakeAuthority {
public:
    // Knows two services: "lictor", which may call "registry".
    FakeAuthority(const Keys& lictor, const Keys& registry, std::string client_id, std::string client_secret);
    ~FakeAuthority();
    FakeAuthority(const FakeAuthority&) = delete;
    FakeAuthority& operator=(const FakeAuthority&) = delete;

    std::string url() const;
    // Every credential given out for the registry, the newest last.
    std::vector<std::string> issued();
    // Whether the registry should take this credential now.
    bool accepts(const std::string& token);
    // The credentials given out so far stop working.
    void expire();
    // The registry leaves the list, or comes back.
    void list_registry(bool listed);
    int sessions();
    // Observations only. No credential or raw request is stored.
    std::atomic<bool> denied{false}, opened{false}, granted{false}, waited{false}, adopted{false};

    const Keys identity = make_keys();

private:
    void answer(const celeritas::Request& request, const celeritas::Reply& reply);
    portus::Json listing() const;

    const std::string lictor_key_;
    const std::string registry_key_;
    const std::string basic_;
    std::mutex mu_;
    std::condition_variable changed_;
    std::vector<std::string> issued_;
    std::size_t expired_ = 0;
    bool listed_ = true;
    int revision_ = 1;
    int sessions_ = 0;
    bool stopping_ = false;
    std::unique_ptr<celeritas::Node> node_;
};

// Plays the registry's side of the contract. It takes the credentials that the authority gave out.
class FakeRegistry {
public:
    using Handler = std::function<void(const celeritas::Request&, const celeritas::Reply&)>;
    FakeRegistry(const Keys& own, const Keys& lictor, FakeAuthority& authority, Handler handler = {}, std::uint16_t port = 0);
    std::string url() const;
    std::uint16_t port() const { return node_->remote_port(); }
    void stop() { node_->stop(); }
    std::vector<std::pair<std::uint16_t, portus::Json>> take();

private:
    void on(std::uint16_t n, const portus::Json& params, const celeritas::Reply& reply);

    std::mutex mu_;
    std::vector<std::pair<std::uint16_t, portus::Json>> seen_;
    std::unique_ptr<celeritas::Node> node_;
};

}  // namespace lictor::tests
