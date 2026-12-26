import { test } from "node:test";
import assert from "node:assert/strict";
import { PermissionHold } from "../src/permission-hold.js";
import { MAX_PERMISSION_HELD, PendingQuestionGate, type InjectHoldDrop } from "../src/pending-question-gate.js";
import { PermissionRuntime } from "../src/permission-runtime.js";
import { createSubmitWatchdog } from "../src/submit-watchdog.js";

const HUMAN = { bypassesMarkerHold: true, source: "discord:1:2:3" };

function stage() {
  const sent: string[] = [];
  const dropped: InjectHoldDrop[] = [];
  const timers: (() => void)[] = [];
  const gate = new PendingQuestionGate((t) => sent.push(t), () => {}, (d) => dropped.push(d));
  const hold = new PermissionHold(gate, (_ms, run) => timers.push(run));
  /** 画面が閉じるのを待つ間を終わらせる。 */
  const settle = () => { for (const run of timers.splice(0)) run(); };
  return { sent, dropped, gate, hold, settle, waiting: () => timers.length };
}

test("permission: text waits, whoever sent it, and goes out in order once it is answered", () => {
  const s = stage();
  s.hold.asked("p1", "toolu_1");
  assert.equal(s.gate.shouldDefer("one", HUMAN), true);
  assert.equal(s.gate.shouldDefer("two", { bypassesMarkerHold: false, source: "auto:x" }), true);
  s.hold.answeredRequest("other");
  assert.equal(s.waiting(), 0);
  s.hold.answeredRequest("p1");
  assert.deepEqual(s.sent, []); // 画面が閉じるまで待つ
  assert.equal(s.hold.isOpen(), true);
  s.settle();
  assert.deepEqual(s.sent, ["one", "two"]);
  assert.equal(s.hold.isOpen(), false);
  assert.equal(s.gate.shouldDefer("three", HUMAN), false);
});

test("permission: an Enter-only inject is the answer, even when text is waiting", () => {
  const s = stage();
  s.hold.asked("p1", null);
  assert.equal(s.gate.shouldDefer("text"), true);
  assert.equal(s.gate.shouldDefer("\r"), false);
  s.hold.answered();
  s.settle();
  assert.deepEqual(s.sent, ["text"]);
  // picker も開いているなら、 Enter は今までどおり止める
  s.gate.openQuestion("q");
  s.hold.asked("p2", null);
  assert.equal(s.gate.shouldDefer("\r"), true);
});

test("permission: what ends it", () => {
  const ends: [string, (hold: PermissionHold) => void, boolean][] = [
    ["its own tool result", (h) => h.noteToolResult("toolu_1"), true],
    ["another tool's result", (h) => h.noteToolResult("toolu_2"), false],
    ["Claude waits for input", (h) => h.noteIdle(), true],
    ["Enter in the terminal", (h) => h.noteLocalKeys("\r"), true],
    ["a number in the terminal", (h) => h.noteLocalKeys("2"), false],
    ["an arrow in the terminal", (h) => h.noteLocalKeys("\x1b[B"), false],
    ["a letter in the terminal", (h) => h.noteLocalKeys("x"), false],
  ];
  for (const [name, end, closes] of ends) {
    const s = stage();
    s.hold.asked("p1", "toolu_1");
    s.gate.shouldDefer("text");
    end(s.hold);
    s.settle();
    assert.equal(s.sent.length === 1, closes, name);
  }
  const late = stage(); // 結果のほうが先に来た
  late.hold.noteToolResult("toolu_1");
  late.hold.asked("p1", "toolu_1");
  assert.equal(late.hold.isOpen(), false);
  const old = stage(); // tool_use_id を渡さない版
  old.hold.asked("p1", null);
  old.hold.noteToolResult("toolu_9");
  old.settle();
  assert.equal(old.hold.isOpen(), false);
});

test("permission: the second of two dialogs keeps the text waiting", () => {
  const s = stage();
  s.hold.asked("p1", "a");
  s.hold.asked("p2", "b");
  s.gate.shouldDefer("text");
  s.hold.answered(); // いちばん古い物
  s.settle();
  assert.deepEqual(s.sent, []);
  s.hold.answeredRequest("p2");
  s.settle();
  assert.deepEqual(s.sent, ["text"]);
});

test("permission: an open ask-marker question holds back only the automatic text afterwards", () => {
  const s = stage();
  s.gate.openQuestion("marker:1", "automatic");
  s.hold.asked("p1", "a");
  s.gate.shouldDefer("from a robot", { bypassesMarkerHold: false });
  s.gate.shouldDefer("from a human", HUMAN);
  s.hold.answered();
  s.settle();
  assert.deepEqual(s.sent, ["from a human"]);
  s.gate.resolveQuestion("marker:1");
  assert.deepEqual(s.sent, ["from a human", "from a robot"]);
});

test("permission: too many, or a session that ends first, is reported for each text", () => {
  const s = stage();
  s.hold.asked("p1", "a");
  for (let i = 0; i <= MAX_PERMISSION_HELD; i += 1) s.gate.shouldDefer(`t${i}`, HUMAN);
  assert.equal(s.gate.deferredCount, MAX_PERMISSION_HELD);
  assert.deepEqual(s.dropped, [{ reason: "hold_queue_full", source: HUMAN.source, chars: 2 }]);
  s.gate.forceClear();
  assert.equal(s.dropped.length, 1 + MAX_PERMISSION_HELD);
  assert.deepEqual(s.dropped[1], { reason: "session_ending", source: HUMAN.source, chars: 2 });
  s.hold.answered();
  s.settle(); // 終わった後に答えが来ても、 何も流さない
  assert.deepEqual(s.sent, []);
});

test("permission: the runtime opens it on the notification and closes it with the answer", async () => {
  const s = stage();
  const keys: string[] = [];
  const runtime = new PermissionRuntime(
    { sessionId: "s", cwd: "/", concordia: { permissionRequest: async () => ({}) }, ptyWriter: (d) => keys.push(d), hold: s.hold },
    { audit: { write: () => {} }, loadLayers: () => [] },
  );
  runtime.observeCheck({ tool_name: "Bash", tool_input: { command: "x" }, tool_use_id: "toolu_1" });
  assert.equal(s.hold.isOpen(), false); // 聞かれるとは限らない
  const asked = await runtime.handleNotification("Claude needs your permission to use Bash");
  assert.equal(s.gate.shouldDefer("text"), true);
  runtime.answer(asked.requestId!, "ask");
  assert.equal(s.waiting(), 0); // 端末で決める
  s.hold.noteToolResult("toolu_2");
  assert.equal(s.waiting(), 0);
  s.hold.noteToolResult("toolu_1");
  s.settle();
  const again = await runtime.handleNotification("Claude needs your permission to use Bash");
  s.gate.shouldDefer("more");
  assert.equal(runtime.answer(again.requestId!, "allow").handled, true);
  assert.deepEqual(keys, ["\r"]);
  s.settle();
  assert.deepEqual(s.sent, ["text", "more"]);
  await runtime.handleNotification("Claude needs your permission to use Bash");
  await runtime.handleNotification("Claude is waiting for your input");
  s.settle();
  assert.equal(s.hold.isOpen(), false);
});

test("submit watchdog: no Enter and no retry while paused", async () => {
  const written: string[] = [];
  let paused = true;
  const watchdog = createSubmitWatchdog({ write: (d) => written.push(d), timeoutMs: 5, maxRetries: 1, paused: () => paused });
  watchdog.arm();
  await new Promise((r) => setTimeout(r, 40));
  assert.deepEqual(written, []);
  paused = false;
  await new Promise((r) => setTimeout(r, 40));
  assert.deepEqual(written, ["\r"]);
  watchdog.stop();
});
