import { test } from "node:test";
import assert from "node:assert/strict";
import { mkdtempSync, rmSync, utimesSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import {
  createStartupInjectGate,
  detectStartupDialog,
  holdAnswerUntilReady,
  sessionStartObservedSince,
  type StartupInjectGateOptions,
} from "../src/startup-inject-gate.js";

type Delivered = Array<[string, string | null | undefined]>;

function makeGate(
  overrides: Partial<StartupInjectGateOptions> & { booted?: { value: boolean } } = {},
): { gate: ReturnType<typeof createStartupInjectGate>; delivered: Delivered } {
  const delivered: Delivered = [];
  const booted = overrides.booted ?? { value: true };
  const gate = createStartupInjectGate({
    deliver: (text, source) => delivered.push([text, source]),
    isBooted: () => booted.value,
    settleMs: 100,
    pollMs: 10,
    providerName: "claude",
    ...overrides,
  });
  return { gate, delivered };
}

/** mock timers は同じ tick 内で新規予約されたタイマーを発火しないため 1ms ずつ進める。 */
function advance(t: { mock: { timers: { tick: (ms: number) => void } } }, ms: number): void {
  for (let i = 0; i < ms; i += 1) t.mock.timers.tick(1);
}

test("startup-inject-gate: holds injects until first output and boot, then settles", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval", "Date"] });
  const booted = { value: false };
  const { gate, delivered } = makeGate({ booted });
  gate.submit("依頼文", "auto:delegation");
  advance(t, 500);
  assert.deepEqual(delivered, [], "no output yet");
  gate.noteOutput("\x1b[2J welcome");
  advance(t, 500);
  assert.deepEqual(delivered, [], "output seen but SessionStart not observed");
  booted.value = true;
  advance(t, 10);
  advance(t, 99);
  assert.deepEqual(delivered, [], "still settling");
  advance(t, 1);
  assert.deepEqual(delivered, [["依頼文", "auto:delegation"]]);
  assert.equal(gate.isOpen(), true);
  gate.stop();
});

test("startup-inject-gate: delivers immediately once open, in order", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const { gate, delivered } = makeGate();
  gate.submit("a", "s1");
  gate.submit("b", "s2");
  gate.noteOutput("x");
  advance(t, 110);
  gate.submit("c", null);
  assert.deepEqual(delivered, [["a", "s1"], ["b", "s2"], ["c", null]]);
  gate.stop();
});

test("startup-inject-gate: opens with nothing held; later injects go straight through", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const { gate, delivered } = makeGate();
  gate.noteOutput("x");
  advance(t, 110);
  assert.equal(gate.isOpen(), true);
  gate.submit("later", "human");
  assert.deepEqual(delivered, [["later", "human"]]);
  gate.stop();
});

test("startup-inject-gate: long hold is reported once with the detected startup dialog", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval", "Date"] });
  const holds: unknown[] = [];
  const { gate, delivered } = makeGate({
    booted: { value: false },
    longHoldMs: 1000,
    onLongHold: (info) => holds.push(info),
  });
  gate.noteOutput("\x1b[1mNew MCP server found in\x1b[0m this project: excubitor");
  gate.submit("依頼文", "auto:delegation");
  advance(t, 990);
  assert.equal(holds.length, 0);
  advance(t, 10);
  assert.deepEqual(holds, [{ held: 1, waitedMs: 1000, dialog: "mcp-server-approval" }]);
  advance(t, 5000);
  assert.equal(holds.length, 1, "reported only once");
  assert.deepEqual(delivered, [], "never injects into the dialog");
  gate.stop();
});

test("startup-inject-gate: a Claude dialog cancels settling and stays held past the notice", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval", "Date"] });
  const holds: unknown[] = [];
  const { gate, delivered } = makeGate({
    longHoldMs: 30_000,
    pollMs: 100,
    onLongHold: (info) => holds.push(info),
  });
  gate.submit("first", "auto:repo-agent-brief");
  gate.noteOutput("? for shortcuts\r\n");
  advance(t, 100); // A ready hook and the first output start settling.
  gate.noteOutput("\x1b[1mNew MCP server");
  gate.noteOutput(" found in\x1b[0m this project: excubitor");
  gate.noteOutput(" ".repeat(40_000)); // The dialog text scrolls out of the buffer.
  advance(t, 30_000);
  assert.equal(gate.isOpen(), false);
  assert.deepEqual(delivered, []);
  assert.equal(holds.length, 1);
  assert.equal((holds[0] as { dialog: string }).dialog, "mcp-server-approval");

  gate.submit("second", "human");
  gate.noteOutput("\x1b[2J");
  advance(t, 1000);
  assert.deepEqual(delivered, [], "clear-screen alone is not proof of readiness");
  gate.noteOutput("\x1b[2m? for shortcuts\x1b[0m");
  advance(t, 199);
  assert.deepEqual(delivered, [], "the gate waits for a fresh settle interval");
  advance(t, 1);
  assert.deepEqual(delivered, [["first", "auto:repo-agent-brief"], ["second", "human"]]);
  assert.equal(holds.length, 1);
  gate.stop();
});

test("startup-inject-gate: shutdown reports a held inject while the dialog is still open", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const drops: unknown[] = [];
  const { gate, delivered } = makeGate({ onDrop: (info) => drops.push(info) });
  gate.noteOutput("New MCP server found in this project: excubitor");
  gate.submit("brief", "auto:repo-agent-brief");
  advance(t, 500);
  gate.stop();
  assert.deepEqual(delivered, []);
  assert.deepEqual(drops, [{ reason: "session_ending", source: "auto:repo-agent-brief", chars: 5 }]);
});

test("startup-inject-gate: hold queue is bounded (oldest dropped)", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const { gate, delivered } = makeGate();
  for (let i = 0; i < 25; i += 1) gate.submit(`m${i}`, "s");
  gate.noteOutput("x");
  advance(t, 110);
  assert.equal(delivered.length, 20);
  assert.equal(delivered[0][0], "m5");
  gate.stop();
});

test("startup-inject-gate: stop discards held injects", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const { gate, delivered } = makeGate();
  gate.submit("a", "s");
  gate.noteOutput("x");
  gate.stop();
  advance(t, 1000);
  gate.submit("b", "s");
  assert.deepEqual(delivered, []);
});

test("detectStartupDialog: recognises claude startup dialogs only", () => {
  assert.equal(
    detectStartupDialog("claude", "\x1b[1mNew MCP server found in\x1b[0m this project: excubitor"),
    "mcp-server-approval",
  );
  assert.equal(
    detectStartupDialog("claude", "Quick safety check: ... \u276f Yes, I trust this folder"),
    "workspace-trust",
  );
  assert.equal(detectStartupDialog("codex", "New MCP server found in this project"), null);
  assert.equal(detectStartupDialog("claude", "? for shortcuts"), null);
  assert.equal(detectStartupDialog("claude", "New MCP server found in this project\r\n"
    + "bypass permissions on (shift+tab to cycle)"), null);
});

test("sessionStartObservedSince: only counts a state file written by this launch", () => {
  const dir = mkdtempSync(join(tmpdir(), "lictor-startup-gate-"));
  try {
    const p = join(dir, "claude-transcript-lictor-x.txt");
    const since = Date.now();
    assert.equal(sessionStartObservedSince(p, since), false, "missing file");
    writeFileSync(p, "C:/x.jsonl");
    const old = new Date(since - 60_000);
    utimesSync(p, old, old);
    assert.equal(sessionStartObservedSince(p, since), false, "stale file from a previous launch");
    const fresh = new Date(since + 10);
    utimesSync(p, fresh, fresh);
    assert.equal(sessionStartObservedSince(p, since), true);
    writeFileSync(p, "");
    assert.equal(sessionStartObservedSince(p, 0), false, "empty file");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test("startup-inject-gate: every inject it discards is reported", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const drops: Array<[string, string | null | undefined]> = [];
  const { gate } = makeGate({
    onDrop: (info) => drops.push([info.reason, info.source]),
  });
  for (let i = 0; i < 21; i += 1) gate.submit("x", `s${i}`);
  assert.deepEqual(drops, [["hold_queue_full", "s0"]]);
  gate.stop();
  assert.equal(drops.length, 21);
  assert.deepEqual(drops[1], ["session_ending", "s1"]);
  gate.submit("late", "late");
  assert.deepEqual(drops.at(-1), ["session_ending", "late"]);
});

test("startup-inject-gate: a failed release is reported", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const drops: string[] = [];
  const { gate } = makeGate({
    deliver: () => { throw new Error("write failed"); },
    onDrop: (info) => drops.push(info.reason),
  });
  gate.submit("x", "s");
  gate.noteOutput("ready");
  advance(t, 110);
  assert.deepEqual(drops, ["delivery_failed"]);
  gate.stop();
});

test("startup-inject-gate: early answers are held; TUI questions and later answers are not", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const { gate, delivered } = makeGate();
  assert.equal(holdAnswerUntilReady(gate, { text: "tui", isTuiQuestion: true }), false);
  assert.equal(holdAnswerUntilReady(gate, { text: "early", isTuiQuestion: false }), true);
  gate.noteOutput("ready");
  advance(t, 110);
  assert.deepEqual(delivered, [["early", "concordia-question-answer"]]);
  assert.equal(holdAnswerUntilReady(gate, { text: "later", isTuiQuestion: false }), false);
  gate.stop();
});
