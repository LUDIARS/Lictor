#include "lictor/sidecar.hpp"

#include <mutex>

#include "lictor/text.hpp"
#include "portus/http.hpp"
#include "portus/json.hpp"

namespace lictor {

using portus::Json;
using portus::Reply;
using portus::RequestContext;

bool is_loopback_peer(const std::string& remote_addr) {
    return remote_addr == "127.0.0.1" || remote_addr == "::1" || remote_addr == "::ffff:127.0.0.1";
}

namespace {

Reply error(int status, const std::string& message) {
    return portus::json(Json::object({{"error", message}}), status);
}

// readJson in sidecar.ts: empty body => {}, otherwise strict JSON.
std::optional<Json> read_json(const RequestContext& ctx, std::string& err) {
    if (ctx.body.empty()) return Json::object();
    try {
        return Json::parse(ctx.body);
    } catch (const std::exception&) {
        err = "invalid JSON";
        return std::nullopt;
    }
}

const std::string* string_field(const Json& body, std::string_view key) {
    const Json* v = body.find(key);
    return v && v->is_string() ? &v->as_string() : nullptr;
}

}  // namespace

struct Sidecar::Impl {
    portus::EventLoop& loop;
    SidecarContext ctx;
    std::mutex title_mu;
    std::optional<std::string> manual_title;
    std::unique_ptr<portus::HttpServer> server;

    Impl(portus::EventLoop& l, SidecarContext c) : loop(l), ctx(std::move(c)) {}

    std::vector<portus::RouteDef> routes() {
        return {
            {"GET", "/v1/health", [](RequestContext&) -> Reply { return Json::object({{"ok", true}}); }},
            {"GET", "/v1/version",
             [this](RequestContext&) -> Reply {
                 return Json::object({{"name", "lictor"}, {"version", ctx.version}});
             }},
            {"POST", "/v1/title",
             [this](RequestContext& rc) -> Reply {
                 std::string err;
                 auto body = read_json(rc, err);
                 if (!body) return error(400, err);
                 const std::string* text = string_field(*body, "text");
                 if (!text) return error(400, "body.text (string) is required");
                 {
                     std::lock_guard lock(title_mu);
                     manual_title = *text;
                 }
                 ctx.terminal->set_title(*text);
                 return Json::object({{"ok", true}});
             }},
            {"POST", "/v1/title/auto",
             [this](RequestContext&) -> Reply {
                 {
                     std::lock_guard lock(title_mu);
                     manual_title.reset();
                 }
                 ctx.terminal->reset_title();
                 return Json::object({{"ok", true}});
             }},
            {"POST", "/v1/rename",
             [this](RequestContext& rc) -> Reply {
                 if (!ctx.pty_writer) {
                     return error(503, "pty not available — sidecar not wrapping a claude session");
                 }
                 std::string err;
                 auto body = read_json(rc, err);
                 if (!body) return error(400, err);
                 const std::string* text = string_field(*body, "text");
                 if (!text) return error(400, "body.text (string) is required");
                 const std::string sanitized = sanitize_rename_arg(*text);
                 if (sanitized.empty()) return error(400, "text is empty after sanitization");
                 ctx.pty_writer("/rename " + sanitized + "\r");
                 return Json::object({{"ok", true}, {"sent", sanitized}});
             }},
            {"POST", "/v1/keys",
             [this](RequestContext& rc) -> Reply {
                 if (!ctx.pty_writer) {
                     return error(503, "pty not available — sidecar not wrapping a claude session");
                 }
                 std::string err;
                 auto body = read_json(rc, err);
                 if (!body) return error(400, err);
                 const std::string* data = string_field(*body, "data");
                 if (!data) return error(400, "body.data (string) is required");
                 const std::string safe = sanitize_key_seq(*data);
                 if (safe.empty()) return error(400, "data is empty after sanitization");
                 ctx.pty_writer(safe);
                 return Json::object({{"ok", true}, {"bytes", static_cast<double>(safe.size())}});
             }},
        };
    }
};

Sidecar::Sidecar(portus::EventLoop& loop, SidecarContext ctx)
    : impl_(std::make_unique<Impl>(loop, std::move(ctx))) {
    portus::HttpServerOptions options;
    options.routes = impl_->routes();
    options.max_body_bytes = kMaxBodyBytes;
    options.worker_threads = 1;
    options.allowed_hosts = {"127.0.0.1", "localhost"};
    // Loopback guard first, before any handler.
    options.middlewares.push_back([](RequestContext& rc, const portus::Next& next) -> Reply {
        if (!is_loopback_peer(rc.remote_addr)) return Reply(403, "{\"error\":\"loopback only\"}");
        return next();
    });
    impl_->server = std::make_unique<portus::HttpServer>(loop, std::move(options));
}

Sidecar::~Sidecar() { close(); }

int Sidecar::listen() { return impl_->server->listen(0, "127.0.0.1"); }

void Sidecar::close() {
    if (impl_ && impl_->server) impl_->server->close();
}

}  // namespace lictor
