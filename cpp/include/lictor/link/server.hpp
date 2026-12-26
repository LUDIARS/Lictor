// Domain: registry-link
#pragma once
// The link's side of the pipe: who may ask, how much at once, and what is passed on.
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "lictor/http.hpp"
#include "lictor/link/pipe.hpp"

namespace lictor::link {

struct ServerOptions {
    std::string client;    // the one account that is served
    std::string registry;  // requests for another registry are turned away
    http::Transport carry;
    std::function<void(const std::string&)> log;  // never gets a request, a reply or a secret
    std::size_t max_requests = 128;               // at once
    std::chrono::milliseconds request_within{5'000};
};

class LinkServer {
public:
    // The listener comes from outside (listen_on): having the name is what makes this the one link of
    // the PC, so it has to come before the session with the authority, of which there is one too.
    LinkServer(std::unique_ptr<Listener> listener, ServerOptions options);
    ~LinkServer();
    LinkServer(const LinkServer&) = delete;
    LinkServer& operator=(const LinkServer&) = delete;

    // Takes no more requests and waits for those under way. Stop what carries them first.
    void stop();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace lictor::link
