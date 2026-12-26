// Domain: session-coordination
#include "lictor/service_operation.hpp"

#include "lictor/http.hpp"
#include "lictor/rt.hpp"

namespace lictor {

namespace {

constexpr std::size_t kMaxNoteUnits = 500;    // Concordia's limits on a declaration
constexpr std::size_t kMaxBranchUnits = 200;

Json refused(const char* reason) { return Json::object({{"ok", false}, {"reason", reason}}); }

// Dropping a declaration twice changes nothing, so an unknown outcome is tried again too.
const char* release_claim(ConcordiaClient& concordia, const ServiceOperation& op, const ServiceOperationTimes& times) {
    const std::int64_t give_up = rt::now_ms() + times.release_window_ms;
    for (;;) {
        try {
            concordia.testing_release(op.session_id, op.service_code);
            return "released";
        } catch (const ConcordiaError& e) {
            if (e.kind == ConcordiaError::Kind::rejected || rt::now_ms() + times.release_retry_ms >= give_up)
                return "release_failed";
        }
        rt::sleep_ms(times.release_retry_ms);
    }
}

// {ok, reason?, control?}
Json control(const std::string& excubitor_url, const ServiceOperation& op, int timeout_ms) {
    http::Request req;
    req.method = "POST";
    req.body = js::stringify(Json::object({{"action", op.action}}));
    req.headers = {{"x-excubitor-actor", "lictor:" + op.session_id}};  // for Excubitor's audit log
    req.timeout_ms = timeout_ms;
    http::Response res;
    try {
        res = http::request(excubitor_url + "/api/v1/services/" + str::encode_uri_component(op.service_code) + "/control", req);
    } catch (const http::NetworkError& e) {
        return refused(e.maybe_sent ? "excubitor_outcome_unknown" : "excubitor_unreachable");
    }
    if (res.status == 404) return refused("service_not_found");
    const auto body = js::parse(res.body);
    const Json* ok = body && body->is_object() ? body->find("ok") : nullptr;
    Json out = res.ok() && ok && *ok == Json(true) ? Json::object({{"ok", true}}) : refused("excubitor_failed");
    if (body && body->is_object()) out.set("control", *body);
    return out;
}

}  // namespace

std::string excubitor_base_url(const proc::Env& env) {
    for (const char* key : {"CONCORDIA_EXCUBITOR_URL", "EXCUBITOR_URL"}) {
        const auto it = env.find(key);
        std::string url = it == env.end() ? std::string() : str::trim(it->second);
        while (!url.empty() && url.back() == '/') url.pop_back();
        if (!url.empty()) return url;
    }
    return "http://127.0.0.1:17332";
}

Json operate_service(ConcordiaClient& concordia, const std::string& excubitor_url, const ServiceOperation& op,
                     const ServiceOperationTimes& times, const ServiceOperationWatch& watch) {
    const std::string note = op.note && !str::trim(*op.note).empty() ? str::trim(*op.note) : op.action + " via implementation tool";
    std::optional<std::string> branch;
    if (op.branch && !op.branch->empty()) branch = str::slice_units(*op.branch, kMaxBranchUnits);
    const auto end = [&](Json out, bool declared) {
        if (watch.releasing) watch.releasing(out);
        if (declared) out.set("claim", release_claim(concordia, op, times));
        return out;
    };
    bool claimed = false;
    try {
        const Json reply = concordia.testing_claim(op.session_id, op.service_code, branch, str::slice_units(note, kMaxNoteUnits));
        claimed = true;
        const Json* conflicts = reply.is_object() ? reply.find("conflicts") : nullptr;
        if (conflicts && conflicts->is_array() && !conflicts->items().empty()) {
            Json out = refused("testing_claim_conflict");
            out.set("conflicts", *conflicts);
            return end(std::move(out), true);
        }
    } catch (const ConcordiaError& e) {
        if (e.kind == ConcordiaError::Kind::outcome_unknown) return end(refused("testing_claim_unavailable"), true);
        // A stopped Concordia cannot take a declaration, and starting it is how it comes back.
        if (e.kind != ConcordiaError::Kind::unavailable || op.action != "start") return end(refused("testing_claim_unavailable"), false);
    }
    if (watch.claimed) watch.claimed(claimed);
    Json out = end(control(excubitor_url, op, times.operate_ms), claimed);
    if (!claimed) out.set("claim", "unrecorded");
    return out;
}

}  // namespace lictor
