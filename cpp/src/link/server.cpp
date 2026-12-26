// Domain: registry-link
#include "lictor/link/server.hpp"

#include <atomic>
#include <exception>
#include <list>
#include <string_view>
#include <thread>
#include <utility>

#include "lictor/link/message.hpp"
#include "lictor/session_secret.hpp"

namespace lictor::link {

namespace {

constexpr std::chrono::milliseconds kReplyWithin{5'000};

ReplyFrame carry(const ServerOptions& options, RequestFrame frame) {
    if (frame.registry != options.registry) return {.body = {}, .reason = "the registry link serves another registry"};
    http::Request req;
    req.method = std::move(frame.method);
    req.body = std::move(frame.body);
    req.timeout_ms = frame.timeout_ms;
    req.headers = {{kSessionIdHeader, std::move(frame.session)}, {kSessionSecretHeader, std::move(frame.secret)}};
    try {
        auto response = options.carry(frame.path, req);
        return {.status = response.status, .body = std::move(response.body), .reason = {}};
    } catch (const http::NetworkError& e) {
        return {.body = {}, .maybe_sent = e.maybe_sent, .reason = e.what()};
    } catch (const std::exception&) {
        return {.body = {}, .maybe_sent = true, .reason = "the registry link failed"};
    }
}

}  // namespace

struct LinkServer::State {
    struct Visit {
        std::thread thread;
        std::atomic<bool> done{false};
    };

    ServerOptions options;
    std::unique_ptr<Listener> listener;
    std::list<Visit> visits;  // the listening thread only
    std::thread thread;

    void serve(Stream& stream, bool full) const {
        const auto until = Clock::now() + options.request_within;
        char version = 0;
        if (!stream.read(&version, 1, until)) return;
        // Not even an answer for anyone else: the account comes from the operating system.
        if (stream.account() != options.client) {
            options.log("turned away a program of another account");
            return;
        }
        const char greeting = version != kVersionByte ? '\0' : full ? kFull : kWelcome;
        if (!stream.write(std::string_view(&greeting, 1), until) || greeting != kWelcome) return;
        auto frame = read_request(stream, until);
        if (!frame) return;
        const ReplyFrame reply = carry(options, std::move(*frame));
        const auto reply_until = Clock::now() + kReplyWithin;
        if (!send(stream, reply, reply_until)) {
            // Too large to carry back: the caller must not take it for "nothing happened".
            (void)send(stream, ReplyFrame{.body = {}, .maybe_sent = true, .reason = "the answer could not be passed back"}, reply_until);
        }
    }

    void reap(bool all) {
        for (auto it = visits.begin(); it != visits.end();) {
            if (!all && !it->done) {
                ++it;
                continue;
            }
            it->thread.join();
            it = visits.erase(it);
        }
    }

    void run() {
        // A few more than the limit are let in, only to be told that it is full.
        const std::size_t most = options.max_requests + 16;
        while (auto stream = listener->accept()) {
            reap(false);
            if (visits.size() >= most) continue;
            const bool full = visits.size() >= options.max_requests;
            Visit& visit = visits.emplace_back();
            try {
                visit.thread = std::thread([this, &visit, full, held = std::move(stream)] {
                    try {
                        serve(*held, full);
                    } catch (const std::exception&) {
                        options.log("a request failed inside the link");
                    }
                    visit.done = true;
                });
            } catch (const std::system_error&) {
                visits.pop_back();
                options.log("no thread is left for a request");
            }
        }
        reap(true);
    }
};

LinkServer::LinkServer(std::unique_ptr<Listener> listener, ServerOptions options) : state_(std::make_unique<State>()) {
    if (!options.log) options.log = [](const std::string&) {};
    state_->options = std::move(options);
    state_->listener = std::move(listener);
    state_->thread = std::thread([state = state_.get()] { state->run(); });
}

LinkServer::~LinkServer() { stop(); }

void LinkServer::stop() {
    state_->listener->stop();
    if (state_->thread.joinable()) state_->thread.join();
}

}  // namespace lictor::link
