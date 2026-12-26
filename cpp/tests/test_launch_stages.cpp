// Domain: session-coordination
#include "test_launch_stages.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "lictor/concordia.hpp"
#include "lictor/event_reactor.hpp"
#include "lictor/launch_stages.hpp"
#include "lictor/rt.hpp"
#include "lictor/startup_inject_gate.hpp"
#include "lictor/turn_result.hpp"

namespace lictor::tests {

namespace {

constexpr const char* kSaid =
    R"({"type":"assistant","message":{"id":"m2","stop_reason":"end_turn","content":[{"type":"text","text":"done"}],"usage":{"input_tokens":3,"cache_read_input_tokens":40,"output_tokens":7}}})";

struct Watched {
    std::vector<std::string> sent;
    int ended = 0;
    int losses = 0;  // how many sends fail before one arrives
    std::shared_ptr<LaunchStages> stages;

    Watched(bool prompt, bool result) {
        LaunchStagesOptions o;
        o.send = [this](const Json& body) {
            if (losses-- > 0) throw ConcordiaError(ConcordiaError::Kind::unavailable, "not sent");
            sent.push_back(js::stringify(body));
        };
        o.has_prompt = prompt;
        o.until_result = result;
        o.on_work_ended = [this] { ++ended; };
        o.settle_ms = 1;
        o.retry_ms = 1;
        stages = LaunchStages::create(std::move(o));
    }
    std::vector<std::string> take() {
        check(stages->flush(5'000), "every report is sent or given up");
        return std::exchange(sent, {});
    }
};

void whole_launch() {
    Watched w(true, true);
    w.losses = 2;
    w.stages->sidecar_open(8123);
    w.stages->cli_started(77);
    w.stages->screen_ready();
    w.stages->transcript_line(kSaid);  // before the prompt: an older turn
    w.stages->prompt_retried();
    w.stages->prompt_arrived();
    w.stages->prompt_arrived();
    w.stages->transcript_line(kSaid);
    w.stages->closed("a.jsonl.gz");
    w.stages->cli_exited(0);
    check(w.take() == std::vector<std::string>{
                          R"({"stage":"sidecar","status":"succeeded","result":{"port":8123}})",
                          R"({"stage":"agent","status":"succeeded","result":{"pid":77}})",
                          R"({"stage":"ready","status":"succeeded","result":{"screen":"input"}})",
                          R"({"stage":"prompt","status":"succeeded","result":{"accepted":true,"attempts":2}})",
                          R"({"stage":"work","status":"succeeded","result":{"outcome":"completed","summary":"done","usage":{"input":43,"output":7}}})",
                          R"({"stage":"close","status":"succeeded","result":{"archived":"a.jsonl.gz"}})",
                      },
          "each stage once, in order, also when a report has to be sent again");
    check(w.ended == 1, "the end of the work ends the session");
}

void shorter_launches() {
    Watched ready(false, false);
    ready.stages->sidecar_open(1);
    ready.stages->cli_started(2);
    ready.stages->screen_ready();
    ready.stages->prompt_arrived();
    ready.stages->cli_exited(3);
    check(ready.take().size() == 3, "without a prompt the launch is over once the screen takes input");

    Watched prompt(true, false);
    prompt.stages->sidecar_open(1);
    prompt.stages->cli_started(2);
    prompt.stages->prompt_arrived();
    prompt.stages->transcript_line(kSaid);
    prompt.stages->closed("x");
    check(prompt.take().size() == 4 && prompt.ended == 0, "a session that is only made ready stays");
}

void failures() {
    Watched gone(true, true);
    gone.stages->sidecar_open(1);
    gone.stages->cli_started(2);
    gone.stages->cli_exited(9);
    rt::sleep_ms(30);  // past settle_ms
    const auto early = gone.take();
    check(early.size() == 2 && early[1] == R"({"stage":"agent","status":"failed","reason":"cli-exited","retryable":false,"exitCode":9})",
          "a CLI that falls at once never counts as started");

    Watched later(true, true);
    later.stages->sidecar_open(1);
    later.stages->cli_started(2);
    later.stages->prompt_arrived();
    later.stages->cli_exited(std::nullopt);
    check(later.take().back() == R"({"stage":"work","status":"failed","reason":"cli-exited","retryable":false})", "later, it fails the stage under way");

    Watched human(true, false);
    human.stages->sidecar_open(1);
    human.stages->cli_started(2);
    human.stages->waiting_for_human();
    human.stages->screen_ready();
    check(human.take().back() == R"({"stage":"ready","status":"failed","reason":"needs-human","retryable":false})", "a dialog that stands is reported");

    Watched turn(true, true);
    turn.stages->sidecar_open(1);
    turn.stages->cli_started(2);
    turn.stages->prompt_arrived();
    turn.stages->transcript_line(R"({"type":"assistant","isApiErrorMessage":true,"message":{"stop_reason":"stop_sequence","content":[{"type":"text","text":"x"}]}})");
    check(turn.take().back() == R"({"stage":"work","status":"failed","reason":"turn-failed","retryable":false})" && turn.ended == 1, "a failed turn ends the session too");
}

std::optional<TurnResult> read(const std::vector<std::string>& lines) {
    TurnWatcher watcher;
    std::optional<TurnResult> out;
    for (const auto& line : lines) {
        if (auto got = watcher.consume(line)) {
            check(!out, "a turn ends once");
            out = std::move(got);
        }
    }
    return out;
}

void turns() {
    const auto claude = read({
        "{broken",
        R"({"type":"assistant","isSidechain":true,"message":{"id":"s","stop_reason":"end_turn","content":[{"type":"text","text":"helper"}],"usage":{"input_tokens":900}}})",
        R"({"type":"assistant","message":{"id":"m1","stop_reason":"tool_use","content":[{"type":"text","text":"let me look"}],"usage":{"input_tokens":10,"output_tokens":5}}})",
        R"({"type":"assistant","message":{"id":"m1","stop_reason":"tool_use","content":[{"type":"tool_use","id":"t","name":"Read","input":{}}],"usage":{"input_tokens":10,"output_tokens":5}}})",
        R"({"type":"user","message":{"content":[{"type":"tool_result","tool_use_id":"t","content":"x"}]}})",
        R"({"type":"assistant","message":{"id":"m2","stop_reason":"end_turn","content":[{"type":"thinking","thinking":"..."}],"usage":{"input_tokens":3,"cache_read_input_tokens":40,"output_tokens":7}}})",
        kSaid,
        kSaid,
    });
    check(claude && claude->succeeded && claude->summary == "done" && claude->input_tokens == 53 && claude->output_tokens == 12,
          "a claude turn: sub-agents left out, a message's usage counted once");
    const auto codex = read({
        R"({"type":"event_msg","payload":{"type":"token_count","info":{"total_token_usage":{"input_tokens":5,"output_tokens":1}}}})",
        R"({"type":"event_msg","payload":{"type":"token_count","info":null}})",
        R"({"type":"event_msg","payload":{"type":"token_count","info":{"total_token_usage":{"input_tokens":50,"output_tokens":9}}}})",
        R"({"type":"event_msg","payload":{"type":"agent_message","message":"said"}})",
        R"({"type":"event_msg","payload":{"type":"task_complete"}})",
    });
    check(codex && codex->succeeded && codex->summary == "said" && codex->input_tokens == 50 && codex->output_tokens == 9, "a codex turn");
    const auto stopped = read({R"({"type":"event_msg","payload":{"type":"turn_aborted","reason":"interrupted"}})"});
    check(stopped && !stopped->succeeded, "a codex turn that was stopped");
}

void gate() {
    std::vector<std::string> seen;
    std::int64_t now = 0;
    StartupInjectGateOptions o;
    o.provider_name = "claude";
    o.poll_ms = 1;
    o.long_hold_ms = 30'000;
    o.now = [&] { return now; };
    o.is_booted = [] { return true; };
    o.on_open = [&] { seen.emplace_back("open"); };
    o.on_dialog_stands = [&] { seen.emplace_back("dialog"); };
    o.deliver = [&](const std::string& text, const InjectSource&) { seen.push_back(text); };
    const auto g = create_startup_inject_gate(std::move(o));
    g.submit("hi", std::nullopt);
    g.note_output("New MCP server found in this project");
    rt::sleep_ms(30);
    check(seen.empty(), "a dialog is given time first");
    now = 60'000;
    for (int i = 0; i < 200 && seen.empty(); ++i) rt::sleep_ms(5);
    rt::sleep_ms(30);
    check(seen == std::vector<std::string>{"dialog"}, "a dialog that stands is told once");
    g.note_output("? for shortcuts");
    for (int i = 0; i < 200 && seen.size() < 3; ++i) rt::sleep_ms(5);
    check(seen == std::vector<std::string>{"dialog", "open", "hi"}, "the gate says that it opens before it lets anything through");
    g.stop();
}

void stop_request() {
    int stops = 0;
    ReactorContext ctx;
    ctx.own_session_id = "me";
    ctx.on_stop = [&] { ++stops; };
    react_to_event(*js::parse(R"({"type":"session.stop","target_session_id":"other"})"), ctx);
    react_to_event(*js::parse(R"({"type":"session.stop"})"), ctx);
    check(stops == 0, "another session's stop is not this one's");
    react_to_event(*js::parse(R"({"type":"session.stop","target_session_id":"me"})"), ctx);
    check(stops == 1, "its own is");
    ctx.on_stop = {};
    react_to_event(*js::parse(R"({"type":"session.stop","target_session_id":"me"})"), ctx);
}

}  // namespace

void launch_stages() {
    const rt::JsScope js;
    whole_launch();
    shorter_launches();
    failures();
    turns();
    gate();
    stop_request();
}

}  // namespace lictor::tests
