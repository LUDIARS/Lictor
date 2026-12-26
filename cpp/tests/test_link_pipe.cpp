// Domain: registry-link
// The pipe between a Lictor and the link: who is served, what a dead or crowded link looks like, and
// which files are taken. One account runs everything here; link_accounts_test.cpp uses several.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "test_link_pipe.hpp"

#include "check.hpp"
#include "lictor/concordia.hpp"
#include "lictor/link/client.hpp"
#include "lictor/link/message.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"
#include "lictor/link/server.hpp"
#include "link_folder.hpp"

namespace lictor::tests {

namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

link::Clock::time_point soon(int ms = 3'000) { return link::Clock::now() + milliseconds(ms); }

http::Request request(const std::string& body, int timeout_ms = 3'000) {
    http::Request out;
    out.method = "POST";
    out.body = body;
    out.timeout_ms = timeout_ms;
    out.headers = {{"x-concordia-session-id", "a"}, {"x-concordia-session-secret", "s"}};
    return out;
}

// What the caller learns: the status, or whether the request may have gone out.
std::pair<int, bool> ask(const link::LinkTarget& target, const http::Request& req) {
    try {
        return {link::request_over_link(target, "/v1/sessions/a/event", req).status, true};
    } catch (const http::NetworkError& e) {
        return {0, e.maybe_sent};
    }
}

const std::pair kNothingDone{0, false};
const std::pair kUnknown{0, true};

template <typename Do>
std::string link_error(Do&& act) {
    try {
        std::forward<Do>(act)();
    } catch (const link::LinkError& e) {
        return e.what();
    }
    return "";
}

void carries(const Folder& folder, const std::string& me) {
    std::mutex mu;
    std::vector<std::string> seen;
    link::LinkServer server(link::listen_on(folder.pipe(), me), {.client = me, .registry = "r", .carry = [&](const std::string& path, const http::Request& req) {
                                 const std::lock_guard lock(mu);
                                 seen.push_back(req.method + " " + path + " " + req.headers[0].second + " " + req.headers[1].second + " " + std::to_string(req.timeout_ms));
                                 if (req.body == "lost") throw http::NetworkError("gone", true);
                                 if (req.body == "never") throw http::NetworkError("no credential", false);
                                 if (req.body == "odd") throw std::runtime_error("inside");
                                 if (req.body == "huge") return http::Response{200, std::string(link::kMaxReplyBytes + 1, 'x'), {}};
                                 return http::Response{201, *req.body, {}};
                             }, .log = {}});
    const link::LinkTarget target{.registry = "r", .pipe = folder.pipe(), .account = me};
    const std::string large(link::kMaxRequestBytes, 'y');
    const auto answer = link::request_over_link(target, "/v1/sessions/a/event", request(large));
    check(answer.status == 201 && answer.body == large, "a request and its answer cross whole");
    check(seen == std::vector<std::string>{"POST /v1/sessions/a/event a s 3000"}, "with its method, path, session and limit");
    check(ask(target, request(large + "y")).first == 413, "a request that is too large is not sent");
    check(ask(target, request("lost")) == kUnknown && ask(target, request("never")) == kNothingDone, "a lost answer and an unsent request stay apart");
    check(ask(target, request("odd")) == kUnknown && ask(target, request("huge")) == kUnknown, "a failure inside the link is no proof that nothing happened");
    auto other = target;
    other.registry = "another";
    check(ask(other, request("x")) == kNothingDone, "a request for another registry is turned away");
    other = target;
    other.account = me + "1";
    const auto before = seen.size();
    check(ask(other, request("x")) == kNothingDone && seen.size() == before, "a link of the wrong account gets no request");

    // Two at once on one name, and what is left when the first is gone.
    check(!link_error([&] { const link::LinkServer second(link::listen_on(folder.pipe(), me), {.client = me, .registry = "r", .carry = {}, .log = {}}); }).empty(), "a second link does not start");
    check(ask(target, request("x")).first == 201, "and the first goes on");
    server.stop();
    check(ask(target, request("x", 500)) == kNothingDone, "a stopped link has done nothing");
}

void turns_away(const Folder& folder, const std::string& me) {
    std::atomic<int> carried = 0;
    std::mutex mu;
    std::string log;
    // Serves an account that is not this one. On Windows the pipe itself refuses this one.
    const std::string served = link::account_of("0") ? me + "1" : "S-1-5-19";
    link::LinkServer server(link::listen_on(folder.pipe(), served), {.client = served, .registry = "r", .carry = [&](const std::string&, const http::Request&) {
                                 ++carried;
                                 return http::Response{200, "", {}};
                             }, .log = [&](const std::string& line) {
                                 const std::lock_guard lock(mu);
                                 log += line;
                             }});
    check(ask({.registry = "r", .pipe = folder.pipe(), .account = me}, request("x")) == kNothingDone && carried == 0, "another account is not served");
    server.stop();
    check(log == "turned away a program of another account", "which the log says, without a request in it");
}

void crowded(const Folder& folder, const std::string& me) {
    std::atomic<int> running = 0;
    std::atomic<bool> go = false;
    link::LinkServer server(link::listen_on(folder.pipe(), me), {.client = me, .registry = "r", .carry = [&](const std::string&, const http::Request&) {
                                 ++running;
                                 while (!go) std::this_thread::sleep_for(milliseconds(5));
                                 return http::Response{200, "", {}};
                             }, .log = {}, .max_requests = 2, .request_within = milliseconds(300)});
    const link::LinkTarget target{.registry = "r", .pipe = folder.pipe(), .account = me};
    std::vector<std::thread> waiting;
    std::atomic<int> served = 0;
    for (int i = 0; i < 2; ++i) waiting.emplace_back([&] { served += ask(target, request("x", 10'000)).first == 200; });
    while (running < 2) std::this_thread::sleep_for(milliseconds(5));
    check(ask(target, request("x")) == kNothingDone, "a full link says so before the request is sent");
    go = true;
    for (auto& one : waiting) one.join();
    check(served == 2, "and serves those it took");

    // Callers that say nothing, or nonsense, lose their place.
    std::vector<std::unique_ptr<link::Stream>> silent;
    for (int i = 0; i < 2; ++i) silent.push_back(link::connect_to(folder.pipe(), soon()));
    std::this_thread::sleep_for(milliseconds(600));
    check(ask(target, request("x")).first == 200, "a silent caller is dropped");
    char welcome = 0;
    const auto rude = link::connect_to(folder.pipe(), soon());
    check(rude && rude->write(std::string_view(&link::kVersionByte, 1), soon()) && rude->read(&welcome, 1, soon()) && welcome == link::kWelcome, "a welcome");
    check(rude->write(std::string(8, '\xff'), soon()) && !rude->read(&welcome, 1, soon()), "a frame that claims too much is dropped");
}

// Someone takes the name before the link does, and answers like it or dies halfway.
void impostor(const Folder& folder, const std::string& me) {
    const auto listener = link::listen_on(folder.pipe(), me);
    const link::LinkTarget target{.registry = "r", .pipe = folder.pipe(), .account = me};
    std::thread dies([&] {
        const auto stream = listener->accept();
        char byte = 0;
        (void)stream->read(&byte, 1, soon());
        (void)stream->write(std::string_view(&link::kWelcome, 1), soon());
        (void)link::read_request(*stream, soon());
    });
    check(ask(target, request("x")) == kUnknown, "a link that dies with the request leaves the outcome open");
    dies.join();
    std::thread silent([&] {
        const auto stream = listener->accept();
        char byte = 0;
        (void)stream->read(&byte, 1, soon());
    });
    check(ask(target, request("x")) == kNothingDone, "one that dies before it has done nothing");
    silent.join();
    listener->stop();
    check(!listener->accept() && !listener->accept(), "a stopped listener stays stopped");
}

void files(const Folder& folder) {
    using link::Guard;
    const std::string mine = folder.write("mine", "text");
#ifndef _WIN32
    check(link::read_guarded(mine, Guard::secret, "f") == "text", "a file of this account alone");
    const std::string open = folder.write("open", "text", fs::perms::owner_all | fs::perms::group_read | fs::perms::others_read);
    check(link_error([&] { (void)link::read_guarded(open, Guard::secret, "f"); }) == "f can be read by another account", "a secret that others can read");
    check(link::read_guarded(open, Guard::settings, "f") == "text", "settings may be read by others");
    const std::string shared = folder.write("shared", "text", fs::perms::owner_all | fs::perms::group_write);
    check(link_error([&] { (void)link::read_guarded(shared, Guard::settings, "f"); }) == "f can be changed by another account", "settings that others can change");
    fs::create_symlink(mine, folder.file("link"));
    check(link_error([&] { (void)link::read_guarded(folder.file("link"), Guard::secret, "f"); }) == "f cannot be read", "a link to a file is not followed");
    check(link::account_of("root") == "0" && link::account_of("0") == "0", "a name and a number of an account");
#else
    check(link::account_of("NT AUTHORITY\\SYSTEM") == "S-1-5-18" && link::account_of("S-1-5-18") == "S-1-5-18", "a name and a SID of an account");
#endif
    check(link_error([&] { (void)link::read_guarded(folder.file("none"), Guard::secret, "f"); }) == "f cannot be read", "a file that is not there");
    check(link_error([&] { (void)link::read_guarded(folder.write("empty", ""), Guard::settings, "f"); }).starts_with("f "), "an empty file");
    check(!link::account_of("no-such-account-here") && !link::account_of(""), "a name of nobody");
}

void target_settings(const std::string& me) {
    const auto refused = [](const proc::Env& env) { return link_error([&] { (void)link::load_link_target(env); }); };
#ifdef _WIN32
    const std::string other = "S-1-5-18";
#else
    const std::string other = me == "0" ? "1" : "0";
#endif
    const auto target = link::load_link_target({{"LICTOR_REGISTRY_SERVICE", "r"}, {"LICTOR_REGISTRY_LINK_ACCOUNT", other}});
    check(target.registry == "r" && target.account == other && target.pipe == link::default_pipe_name(), "complete settings");
    check(refused({{"LICTOR_REGISTRY_SERVICE", "r"}}) == "LICTOR_REGISTRY_LINK_ACCOUNT is not set", "half a setting is an error, not a fall back");
    check(refused({{"LICTOR_REGISTRY_SERVICE", "r"}, {"LICTOR_REGISTRY_LINK_ACCOUNT", me}}) == "LICTOR_REGISTRY_LINK_ACCOUNT is the account that Lictor runs as",
          "a link that shares this account protects nothing");
    check(refused({{"LICTOR_REGISTRY_SERVICE", "r"}, {"LICTOR_REGISTRY_LINK_ACCOUNT", "no-such-account-here"}}) == "LICTOR_REGISTRY_LINK_ACCOUNT names no account of this PC", "nobody");
    // Without a link, a registration fails at once and the session goes on alone.
    const auto started = std::chrono::steady_clock::now();
    check(ask({.registry = "r", .pipe = "/nonexistent-lictor-link", .account = other}, request("x")) == kNothingDone && std::chrono::steady_clock::now() - started < milliseconds(1'500),
          "a link that is not there is told at once");
}

}  // namespace

void link_pipe() {
    const std::string me = link::own_account();
    const Folder folder;
    carries(folder, me);
    turns_away(folder, me);
    crowded(folder, me);
    impostor(folder, me);
    files(folder);
    target_settings(me);
}

}  // namespace lictor::tests
