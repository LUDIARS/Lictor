// Domain: context-injection
#include "lictor/event_reactor.hpp"

#include <cmath>

#include "lictor/osc.hpp"
#include "lictor/rt.hpp"

namespace lictor {

Json NotifyState::to_json() const {
    return Json::object({{"mark", json_opt_string(mark)}, {"expiresAt", json_opt_string(expires_at)}});
}

NotifyState new_notify_state() { return {}; }

bool is_notify_stale(const NotifyState& state) {
    if (!state.mark) return true;
    if (!state.expires_at) return false;
    const auto t = rt::parse_iso_ms(*state.expires_at);
    return t && rt::now_ms() > *t;
}

namespace {
bool is_integer(const Json* v) {
    return v && v->is_number() && std::isfinite(v->as_number()) && std::trunc(v->as_number()) == v->as_number();
}

void set_notify(ReactorContext& ctx, const std::string& mark, int ttl_ms) {
    ctx.notify_state->mark = mark;
    ctx.notify_state->expires_at = rt::iso_from_ms(rt::now_ms() + ttl_ms);
    ctx.refresh_auto_title();
}

bool own(const Json* v, const ReactorContext& ctx) {
    return v && v->is_string() && ctx.own_session_id && v->as_string() == *ctx.own_session_id;
}

void left_out(const ReactorContext& ctx, const char* reason, const char* event_type, const std::optional<std::string>& source,
              const std::string& body) {
    if (ctx.on_drop) ctx.on_drop({"delivery", reason, event_type, source, static_cast<double>(str::utf16_length(body))});
}
}  // namespace

void react_to_event(const Json& ev, ReactorContext& ctx) {
    if (!ev.is_object()) return;
    const Json& type = ev.at("type");

    if (type == Json("session.inject")) {
        const Json* target = ev.find("target_session_id");
        if (!target || !target->is_string()) return;
        if (!own(target, ctx)) return;
        const Json* text = ev.find("text");
        if (!text || !text->is_string() || text->as_string().empty()) return;
        std::optional<std::string> source;
        if (const Json* s = ev.find("source"); s && s->is_string()) source = s->as_string();
        const Json* delivery = ev.find("delivery_id");
        // Without an id nothing tells a repeat from a text that was meant to be sent twice.
        if (ctx.handled && delivery && delivery->is_string() && !delivery->as_string().empty()) {
            const auto seen = ctx.handled->inject(delivery->as_string(), text->as_string(), source);
            if (seen != HandledEvents::Seen::first) {
                left_out(ctx, seen == HandledEvents::Seen::repeated ? "duplicate_delivery" : "delivery_conflict", "session.inject", source,
                         text->as_string());
                return;
            }
        }
        if (ctx.on_inject) ctx.on_inject(text->as_string(), source);
        return;
    }

    if (type == Json("session.stop")) {
        if (own(ev.find("target_session_id"), ctx) && ctx.on_stop) ctx.on_stop();
        return;
    }

    if (type == Json("permission.answered")) {
        if (!own(ev.find("target_session_id"), ctx)) return;
        const Json* request = ev.find("request_id");
        const Json* decision = ev.find("decision");
        if (!request || !request->is_string() || request->as_string().empty()) return;
        if (!decision || (*decision != Json("allow") && *decision != Json("deny"))) return;
        if (ctx.on_answer_permission) ctx.on_answer_permission(request->as_string(), decision->as_string());
        return;
    }

    if (type == Json("question.answered")) {
        const Json* target = ev.find("target_session_id");
        if (!target || !target->is_string()) return;
        if (!own(target, ctx)) return;
        const Json* qid = ev.find("question_id");
        if (!is_integer(qid)) return;
        const Json* idx = ev.find("answer_index");
        const double index = is_integer(idx) ? idx->as_number() : -1;
        const Json* text = ev.find("answer_text");
        AnswerQuestion a{qid->as_number(), index, text && text->is_string() ? text->as_string() : ""};
        // A question is answered once, so a second answer to the same one is a repeat.
        if (ctx.handled && !ctx.handled->answer(a.question_id)) {
            left_out(ctx, "duplicate_delivery", "question.answered", std::nullopt, a.text);
            return;
        }
        if (ctx.on_answer_question) ctx.on_answer_question(a);
        return;
    }

    if (type == Json("taskflow.completion_detected")) {
        if (!own(ev.find("session_id"), ctx)) return;
        const Json* outcome = ev.find("outcome");
        if (!outcome || !outcome->is_string()) return;
        const Json* pr = ev.find("pr_number");
        TaskCompletion c{is_integer(pr) ? std::optional<double>(pr->as_number()) : std::nullopt, outcome->as_string()};
        if (ctx.on_task_completion) ctx.on_task_completion(c);
        return;
    }

    const Json* kind_v = ev.find("kind");
    if (!kind_v || !kind_v->is_string() || kind_v->as_string().empty()) return;
    const std::string& kind = kind_v->as_string();
    const Json* payload_v = ev.find("payload");
    const Json payload = payload_v && (payload_v->is_object() || payload_v->is_array()) ? *payload_v : Json::object();

    if (kind == "chat" || kind == "chat.posted" || kind == "chat.message") {
        // payload.session_id ?? payload.author_label ?? null
        const Json* from = payload.find("session_id");
        if (!from || from->is_null()) from = payload.find("author_label");
        if (from && !from->is_null() && js::truthy(*from) && own(from, ctx)) return;  // our own echo
        set_notify(ctx, "[!]", 90000);
        return;
    }
    if (kind == "conflict_detected" || kind == "monitor.conflict") {
        ctx.refresh_auto_title();
        return;
    }
    if (kind == "session.pending_task" || kind == "pending_task.added" || kind == "pending_task.queued") {
        ctx.on_pending_task_hint();
        return;
    }
}

std::string compose_title_with(const AutoTitleOptions& base_inputs, const TitleMarks& marks) {
    const std::string base = build_auto_title(base_inputs);
    std::vector<std::string> parts;
    if (marks.notify && !marks.notify->empty()) parts.push_back(*marks.notify);
    if (marks.conflict && !marks.conflict->empty()) parts.push_back(*marks.conflict);
    const std::string prefix = str::join(parts, " ");
    if (prefix.empty()) return base;
    if (base.empty()) return prefix;
    return prefix + " " + base;
}

void apply_title_with_marks(const TitleState& title_state, const AutoTitleOptions& base_inputs, const TitleMarks& marks) {
    if (title_state.manual_override) return;
    const std::string title = compose_title_with(base_inputs, marks);
    if (!title.empty()) osc::set_title(title);
}

}  // namespace lictor
