// Domain: session-coordination
#include "lictor/sidecar_chains.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <utility>

// @implements spec/interface/sidecar-http-api.md
namespace lictor {

namespace {
// Everyone who reaches the sidecar is this PC's user, so callers are not told apart.
const portus::ChainPeer kCaller{"lictor-cli", ""};
constexpr int kAnswerMs = static_cast<int>(portus::kChainMaxWaitMs) + 5'000;

portus::ChainHostOptions host_options() {
    portus::ChainHostOptions options;
    options.max_body_bytes = portus::kChainJsonMaxEnvelopeBytes;
    options.max_active = 16;
    options.max_active_per_service = 16;
    return options;
}

portus::ChainHttpAnswer invalid(const std::string& problem) {
    return portus::chain_http_refusal(400, {portus::to_string(portus::ChainError::invalid_argument), false, problem});
}
}  // namespace

// ---- ChainRun

void ChainRun::change(const std::function<void(portus::ChainTree&, std::int64_t)>& with) {
    auto* tree = chains_->host_.tree(key_);
    if (!tree) return;
    const std::int64_t now = rt::now_ms();
    with(*tree, now);
    portus::ChainHostOutput out;
    chains_->host_.flush(key_, now, out);
    chains_->deliver(out);
}

std::string ChainRun::add(const std::string& name, const std::string& after, bool required, const std::string& parent) {
    std::string step;
    change([&](portus::ChainTree& tree, std::int64_t now) {
        portus::UnitSpec spec;
        spec.name = name;
        spec.after = after;
        spec.required = required;
        step = tree.add(parent, spec, now).unit;
    });
    return step;
}

void ChainRun::start(const std::string& step) {
    change([&](portus::ChainTree& tree, std::int64_t now) { (void)tree.start(step, now); });
}

void ChainRun::done(const std::string& step, std::optional<portus::Json> result, portus::UnitEffect effect) {
    change([&](portus::ChainTree& tree, std::int64_t now) {
        (void)tree.start(step, now);
        if (result) (void)tree.set_result(step, std::move(*result));
        (void)tree.finish(step, now, effect);
    });
}

void ChainRun::fail(const std::string& step, const std::string& kind, bool retryable, portus::UnitEffect effect, std::optional<portus::Json> result) {
    change([&](portus::ChainTree& tree, std::int64_t now) {
        (void)tree.start(step, now);
        if (result) (void)tree.set_result(step, std::move(*result));
        (void)tree.fail(step, {.kind = kind, .retryable = retryable, .retry_after_ms = std::nullopt}, effect, now);
    });
}

void ChainRun::finish(portus::Json data) {
    change([&](portus::ChainTree& tree, std::int64_t now) {
        (void)tree.set_data(std::move(data), now);
        (void)tree.finish(kRoot, now);
    });
}

void ChainRun::finish_failed(const std::string& kind, portus::Json data) {
    change([&](portus::ChainTree& tree, std::int64_t now) {
        (void)tree.set_data(std::move(data), now);
        (void)tree.fail(kRoot, {.kind = kind, .retryable = false, .retry_after_ms = std::nullopt}, portus::UnitEffect::unknown, now);
    });
}

// ---- SidecarChains

SidecarChains::SidecarChains() : host_(host_options()) {}

bool SidecarChains::asked_for(const portus::Json& body) { return body.is_object() && body.find("ctx"); }

std::uint64_t SidecarChains::open(Answer& answer) {
    waiting_.emplace(++last_request_, answer);
    return last_request_;
}

void SidecarChains::deliver(portus::ChainHostOutput& out) {
    for (const auto& frame : out.frames) {
        const auto found = waiting_.find(frame.to.connection);
        if (found == waiting_.end()) continue;  // the rest of a long envelope is read with afterSeq
        found->second.resolve(portus::chain_http_answer(frame));
        waiting_.erase(found);
    }
    // Nothing here can be stopped half way: the work goes on, and its steps are closed already.
    for (const auto& key : out.check)
        if (auto* tree = host_.tree(key)) (void)tree->take_stops();
    out = {};

    if (timer_) rt::clear_timer(*timer_);
    timer_.reset();
    const auto due = host_.next_due();
    if (closed_ || !due) return;
    const auto wait = std::clamp<std::int64_t>(*due - rt::now_ms(), 0, 60'000);
    timer_ = rt::set_timeout(static_cast<int>(wait), [weak = weak_from_this()] {
        const auto self = weak.lock();
        if (!self) return;
        self->timer_.reset();
        portus::ChainHostOutput polled;
        self->host_.poll(rt::now_ms(), polled);
        self->deliver(polled);
    });
}

portus::ChainHttpAnswer SidecarChains::begin(const std::string& body, ChainWork work) {
    auto start = portus::parse_chain_start(body);
    if (!start.value) return invalid(start.problem);
    const auto& context = start.value->context;
    if (context.call != ChainRun::kRoot) return invalid("ctx.call must be \"1\"");
    if (closed_) return portus::chain_http_refusal(portus::ChainError::unavailable);

    portus::ChainOperation operation;
    operation.operation = work.number;
    operation.root_name = work.name;
    operation.timeout_ms = work.timeout_ms;
    operation.required_units = work.steps + 1;
    operation.required_depth = work.depth;
    const portus::ChainKey key{kCaller.service, context.chain, context.call};
    const auto busy = running_.find(work.number);
    if (busy != running_.end() && busy->second != key) return portus::chain_http_refusal(portus::ChainError::busy);

    Answer answer;
    portus::ChainDestination from;
    from.connection = open(answer);
    from.request_id = 1;
    from.encoding = portus::ChainEncoding::json;
    from.answer_only = true;
    portus::ChainHostOutput out;
    const auto admission = host_.accept(kCaller, operation, context,
                                        portus::chain_request_digest(operation.operation, operation.contract_version, start.value->params), from,
                                        rt::now_ms(), out);
    if (admission.kind == portus::ChainAdmission::Kind::refused) {
        waiting_.erase(from.connection);
        return portus::chain_http_refusal(admission.error);
    }
    if (admission.kind == portus::ChainAdmission::Kind::started) {
        running_.insert_or_assign(work.number, key);
        (void)host_.tree(key)->start(ChainRun::kRoot, rt::now_ms());
        host_.flush(key, rt::now_ms(), out);
        rt::spawn([self = shared_from_this(), key, work = std::move(work)] {
            ChainRun run(self, key);
            try {
                work.run(run);
            } catch (const std::exception& e) {
                std::fputs(("lictor: " + work.name + " failed: " + e.what() + "\n").c_str(), stderr);
                run.finish_failed("unexpected-failure", portus::Json::object());
            }
            self->running_.erase(work.number);
        });
    }
    deliver(out);
    return answer.get_for(kAnswerMs).value_or(portus::chain_http_refusal(portus::ChainError::unavailable));
}

portus::ChainHttpAnswer SidecarChains::read(std::string_view chain, std::string_view call, std::string_view query) {
    const auto request = portus::parse_chain_http_read(chain, call, query);
    if (!request.value) return invalid(request.problem);
    Answer answer;
    portus::ChainDestination from;
    from.connection = open(answer);
    from.request_id = 1;
    from.encoding = portus::ChainEncoding::json;
    from.answer_only = true;
    portus::ChainHostOutput out;
    if (const auto error = host_.read(kCaller, *request.value, from, rt::now_ms(), out)) {
        waiting_.erase(from.connection);
        return portus::chain_http_refusal(*error);
    }
    deliver(out);
    return answer.get_for(kAnswerMs).value_or(portus::chain_http_refusal(portus::ChainError::unavailable));
}

portus::ChainHttpAnswer SidecarChains::cancel(std::string_view chain, std::string_view call, std::string_view body) {
    const auto request = portus::parse_chain_http_cancel(chain, call, body);
    if (!request.value) return invalid(request.problem);
    portus::ChainHostOutput out;
    const auto result = host_.cancel(kCaller, *request.value, rt::now_ms(), out);
    deliver(out);
    return result.error ? portus::chain_http_refusal(*result.error) : portus::chain_http_cancel_answer(result.reply);
}

void SidecarChains::close() {
    closed_ = true;
    if (timer_) rt::clear_timer(*timer_);
    timer_.reset();
    for (const auto& [id, answer] : std::exchange(waiting_, {})) answer.resolve(portus::chain_http_refusal(portus::ChainError::unavailable));
}

}  // namespace lictor
