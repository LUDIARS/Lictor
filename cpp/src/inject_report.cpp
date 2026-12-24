// Domain: context-injection
#include "lictor/inject_report.hpp"

#include <cstdio>

#include "lictor/rt.hpp"

namespace lictor {

std::string log_safe_source(const std::optional<std::string>& source) {
    if (!source || source->empty()) return "?";
    std::string stripped;
    for (const char c : *source) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f) continue;
        stripped += c;
    }
    return stripped.empty() ? "?" : str::slice_units(stripped, 120);
}

InjectReporter create_inject_reporter(std::function<std::optional<InjectReportTarget>()> target,
                                      std::string provider_name, std::function<void(const std::string&)> log) {
    if (!log) log = [](const std::string& m) { std::fputs(("lictor: " + m + "\n").c_str(), stderr); };
    return [target = std::move(target), provider_name = std::move(provider_name), log](const std::string& kind,
                                                                                       const Json& payload) {
        const auto current = target();
        if (!current) return;
        Json body = payload.is_object() ? payload : Json::object();
        body.set("provider", provider_name);
        ConcordiaEventPayload ev;
        ev.kind = kind;
        ev.payload = std::move(body);
        // void client.event(...).catch(failed)
        rt::spawn([current = *current, ev = std::move(ev), kind, log] {
            try {
                current.event(current.session_id, ev);
            } catch (const std::exception& e) {
                log("failed to report " + kind + " to Concordia: " + e.what());
            } catch (...) {
                log("failed to report " + kind + " to Concordia: unknown error");
            }
        });
    };
}

Json inject_drop_payload(const InjectDrop& drop) {
    Json o = Json::object();
    o.set("stage", drop.stage);
    o.set("reason", drop.reason);
    o.set("event_type", drop.event_type);
    o.set("source", drop.source ? Json(log_safe_source(drop.source)) : Json(nullptr));
    o.set("chars", drop.chars ? Json(*drop.chars) : Json(nullptr));
    return o;
}

}  // namespace lictor
