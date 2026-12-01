import { test } from "node:test";
import assert from "node:assert/strict";
import {
  createSessionEventRelay,
  type SessionEventRelayOptions,
} from "../src/session-event-relay.js";
import type { InjectDrop } from "../src/inject-report.js";

const OWN = "lictor-own";

function makeRelay(overrides: Partial<SessionEventRelayOptions> = {}) {
  const drops: InjectDrop[] = [];
  const seen: unknown[] = [];
  const relay = createSessionEventRelay({
    sessionId: OWN,
    onDrop: (drop) => drops.push(drop),
    ...overrides,
  });
  const attach = (): void => relay.attach({
    onMessage: (message) => seen.push(message),
    onDisconnect: () => seen.push("disconnected"),
  });
  return { relay, drops, seen, attach };
}

const inject = (text: string, target = OWN) =>
  ({ type: "session.inject", target_session_id: target, text, source: "s" });

/** mock timers は同じ tick 内で新規予約されたタイマーを発火しないため 1ms ずつ進める。 */
function advance(t: { mock: { timers: { tick: (ms: number) => void } } }, ms: number): void {
  for (let i = 0; i < ms; i += 1) t.mock.timers.tick(1);
}

test("session-event-relay: holds only delivery events addressed to this session", () => {
  const { relay, seen, attach, drops } = makeRelay({ maxHeld: 3 });
  const answered = { type: "question.answered", target_session_id: OWN, answer_text: "a" };
  const completion = { type: "taskflow.completion_detected", session_id: OWN, outcome: "done" };
  const first = inject("a");
  relay.receive(first);
  relay.receive(answered);
  relay.receive(completion);
  // 他セッション宛てや broadcast の雑音は、 件数があっても配送分を押し出さない。
  for (let i = 0; i < 100; i += 1) relay.receive({ type: "transcript.frame", i });
  relay.receive(inject("other", "lictor-other"));
  assert.deepEqual(seen, []);
  attach();
  assert.deepEqual(seen, [first, answered, completion]);
  assert.deepEqual(drops, []);
});

test("session-event-relay: passes everything through once attached", () => {
  const { relay, seen, attach } = makeRelay();
  attach();
  const frame = { type: "transcript.frame" };
  relay.receive(frame);
  relay.disconnected();
  assert.deepEqual(seen, [frame, "disconnected"]);
});

test("session-event-relay: replays the latest hello first, and forgets it on disconnect", () => {
  const hello = { type: "hello", session_id: OWN, registered: true };
  const live = makeRelay();
  live.relay.receive(inject("a"));
  live.relay.receive(hello);
  live.attach();
  assert.deepEqual(live.seen, [hello, inject("a")]);

  const dropped = makeRelay();
  dropped.relay.receive(hello);
  dropped.relay.disconnected();
  dropped.attach();
  assert.deepEqual(dropped.seen, []);
});

test("session-event-relay: reports the oldest event when the hold queue is full", () => {
  const { relay, drops, seen, attach } = makeRelay({ maxHeld: 2 });
  relay.receive(inject("one"));
  relay.receive(inject("two2"));
  relay.receive(inject("three"));
  assert.deepEqual(drops, [{
    stage: "pre_attach", reason: "hold_queue_full", eventType: "session.inject", source: "s", chars: 3,
  }]);
  attach();
  assert.deepEqual(seen, [inject("two2"), inject("three")]);
});

test("session-event-relay: reports events that outlive the hold period", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "Date"] });
  const { relay, drops, seen, attach } = makeRelay({ maxHeldMs: 100 });
  relay.receive(inject("old"));
  advance(t, 60);
  relay.receive(inject("new"));
  advance(t, 40);
  assert.deepEqual(drops.map((d) => [d.reason, d.chars]), [["hold_expired", 3]]);
  attach();
  assert.deepEqual(seen, [inject("new")]);
  advance(t, 200);
  assert.equal(drops.length, 1, "attached relay holds nothing to expire");
});

test("session-event-relay: stop reports held and late deliveries once", () => {
  const { relay, drops, seen, attach } = makeRelay();
  relay.receive(inject("held"));
  relay.stop();
  relay.stop();
  relay.receive(inject("late"));
  attach();
  assert.deepEqual(drops.map((d) => [d.stage, d.reason]), [
    ["pre_attach", "session_ending"], ["dispatch", "session_ending"],
  ]);
  assert.deepEqual(seen, []);
});

test("session-event-relay: a dispatch failure is reported and does not stop the rest", () => {
  const drops: InjectDrop[] = [];
  const seen: string[] = [];
  const relay = createSessionEventRelay({ sessionId: OWN, onDrop: (drop) => drops.push(drop) });
  relay.receive(inject("boom"));
  relay.receive(inject("ok"));
  relay.attach({
    onMessage: (message) => {
      const { text } = message as { text: string };
      if (text === "boom") throw new Error("dispatch");
      seen.push(text);
    },
  });
  assert.deepEqual(seen, ["ok"]);
  assert.deepEqual(drops.map((d) => [d.stage, d.reason, d.chars]), [["dispatch", "delivery_failed", 4]]);
});
