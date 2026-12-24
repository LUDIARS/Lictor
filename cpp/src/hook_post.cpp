// Domain: session-coordination
#include "lictor/hook_post.hpp"

#include <cmath>

#include "lictor/platform.hpp"
#include "portus/net.hpp"

namespace lictor {

std::optional<int> valid_hook_port(std::optional<double> port) {
    if (!port || !std::isfinite(*port) || std::floor(*port) != *port || *port <= 0 || *port > 65535) return std::nullopt;
    return static_cast<int>(*port);
}

void copy_if_present(Json& out, const Json& in, std::string_view from, const std::string& to) {
    if (const Json* v = in.find(from)) out.set(to.empty() ? std::string(from) : to, *v);
}

int run_hook_post(HookPlanner plan, std::size_t max_stdin, const std::function<void(const std::string& body)>& on_response) {
    try {
        bool too_large = false;
        const std::string in = platform::read_stdin_all(max_stdin, too_large);
        if (too_large) return 0;
        const auto port_env = platform::getenv_utf8("LICTOR_PORT");
        const auto post = plan(in, port_env && !port_env->empty() ? str::to_number(*port_env) : std::nullopt);
        if (!post) return 0;
        portus::FetchRequest req;
        req.method = "POST";
        req.headers.push_back({"content-type", "application/json"});
        req.body = post->body.dump();
        req.timeout_ms = post->timeout_ms;
        req.max_response_bytes = 1024 * 1024;
        std::string response;
        try {
            response = portus::fetch("http://127.0.0.1:" + std::to_string(post->port) + post->path, req).body;
        } catch (const std::exception&) {
            return 0;  // sidecar unreachable or slow: fail open
        }
        if (on_response) on_response(response);
    } catch (...) {
        // Hooks never block a tool call.
    }
    return 0;
}

}  // namespace lictor
