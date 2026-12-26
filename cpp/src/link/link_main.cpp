// Domain: registry-link
// lictor-link: one process per PC, of an account of its own. It keeps the session with the authority,
// and passes the requests of the Lictors on this PC to the session registry.
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <utility>

#include <portus/event_loop.hpp>
#include <portus/stop_signal.hpp>

#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"
#include "lictor/link/server.hpp"
#include "lictor/link/settings.hpp"
#include "lictor/platform.hpp"
#include "lictor/registry/registry_link.hpp"
#include "lictor/version.hpp"

namespace {

constexpr const char* kUsage = "usage: lictor-link --config <settings file>\n       lictor-link --version\n";

void say(const std::string& line) {
    static std::mutex mu;
    const std::lock_guard lock(mu);
    std::fputs(("lictor-link: " + line + "\n").c_str(), stdout);
    std::fflush(stdout);
}

void run(const std::string& path) {
    lictor::link::LinkSettings settings = lictor::link::load_link_settings(path);
    settings.registry.log = say;
    portus::EventLoop loop;
    const portus::StopSignal stopping(loop, [&loop](portus::StopReason) { loop.stop(); });
    const std::string service = settings.registry.service;
    // First: a second link must end here, before it takes the session with the authority from the first.
    auto listener = lictor::link::listen_on(settings.pipe, settings.client);
    lictor::registry::RegistryLink registry(std::move(settings.registry));
    lictor::link::LinkServer server(std::move(listener), {.client = settings.client,
                                                          .registry = service,
                                                          .carry = [&registry](const std::string& target, const lictor::http::Request& req) { return registry.request(target, req); },
                                                          .log = say});
    say("ready; the key's fingerprint is " + registry.fingerprint());
    loop.run();
    registry.stop();
    server.stop();
    say("stopped");
}

}  // namespace

int main(int argc, char** argv) {
    const auto args = lictor::platform::args_utf8(argc, argv);
    if (args.size() == 1 && args[0] == "--version") {
        std::puts(lictor::kLictorVersion);
        return 0;
    }
    if (args.size() != 2 || args[0] != "--config") {
        std::fputs(kUsage, stderr);
        return 2;
    }
    try {
        lictor::link::seal_process();
        run(args[1]);
        return 0;
    } catch (const std::exception& e) {
        std::fputs((std::string("lictor-link: ") + e.what() + "\n").c_str(), stderr);
        return 1;
    }
}
