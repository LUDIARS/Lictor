import { test } from "node:test";
import assert from "node:assert/strict";
import {
  createSubmitWatchdog,
  DEFAULT_SUBMIT_WATCHDOG_MAX_RETRIES,
} from "../src/submit-watchdog.js";

/** mock timers は同じ tick 内で新規予約されたタイマーを発火しないため 1ms ずつ進める。 */
function advance(t: { mock: { timers: { tick: (ms: number) => void } } }, ms: number): void {
  for (let i = 0; i < ms; i += 1) t.mock.timers.tick(1);
}

test("submit-watchdog: stops after maxRetries and reports give-up once", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "Date"] });
  const writes: string[] = [];
  const giveUps: unknown[] = [];
  const wd = createSubmitWatchdog({
    write: (d) => writes.push(d),
    timeoutMs: 10,
    maxRetries: 3,
    onGiveUp: (info) => giveUps.push(info),
  });
  wd.arm({ source: "auto:goal-and-go", chars: 42 });
  advance(t, 30);
  assert.equal(writes.length, 3);
  assert.equal(giveUps.length, 0);
  advance(t, 10);
  assert.deepEqual(giveUps, [{ source: "auto:goal-and-go", chars: 42, retries: 3, waitedMs: 40 }]);
  advance(t, 1000);
  assert.equal(writes.length, 3, "no more Enter after give-up");
  assert.equal(giveUps.length, 1, "give-up is reported only once");
});

test("submit-watchdog: a new arm after give-up starts a fresh bounded loop", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  let giveUps = 0;
  const wd = createSubmitWatchdog({
    write: (d) => writes.push(d),
    timeoutMs: 10,
    maxRetries: 1,
    onGiveUp: () => { giveUps += 1; },
  });
  wd.arm();
  advance(t, 20);
  assert.equal(giveUps, 1);
  wd.arm();
  advance(t, 20);
  assert.equal(writes.length, 2);
  assert.equal(giveUps, 2);
});

test("submit-watchdog: user frame before the limit suppresses give-up", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  let giveUps = 0;
  const wd = createSubmitWatchdog({
    write: () => {},
    timeoutMs: 10,
    maxRetries: 2,
    onGiveUp: () => { giveUps += 1; },
  });
  wd.arm();
  advance(t, 20);
  wd.noteUserMessage();
  advance(t, 100);
  assert.equal(giveUps, 0);
});

test("submit-watchdog: invalid maxRetries falls back to the default", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  let gaveUp = false;
  const wd = createSubmitWatchdog({
    write: (d) => writes.push(d),
    timeoutMs: 10,
    maxRetries: 0,
    onGiveUp: () => { gaveUp = true; },
  });
  wd.arm();
  advance(t, 10 * (DEFAULT_SUBMIT_WATCHDOG_MAX_RETRIES + 1));
  assert.equal(writes.length, DEFAULT_SUBMIT_WATCHDOG_MAX_RETRIES);
  assert.equal(gaveUp, true);
});

test("submit-watchdog: keeps sending Enter until a user message is observed", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  const wd = createSubmitWatchdog({ write: (d) => writes.push(d), timeoutMs: 15 });
  wd.arm();
  advance(t, 14);
  assert.deepEqual(writes, []);
  advance(t, 1);
  advance(t, 15);
  wd.noteUserMessage();
  const countAtStop = writes.length;
  advance(t, 100);
  assert.equal(countAtStop, 2);
  assert.equal(writes.length, countAtStop);
  assert.deepEqual(writes, Array.from({ length: writes.length }, () => "\r"));
});

test("submit-watchdog: noteUserMessage cancels before first Enter", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  const wd = createSubmitWatchdog({ write: (d) => writes.push(d), timeoutMs: 30 });
  wd.arm();
  advance(t, 10);
  wd.noteUserMessage();
  advance(t, 100);
  assert.deepEqual(writes, []);
});

test("submit-watchdog: timeoutMs<=0 disables watchdog", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  const wd = createSubmitWatchdog({ write: (d) => writes.push(d), timeoutMs: 0 });
  wd.arm();
  advance(t, 100);
  assert.deepEqual(writes, []);
});

test("submit-watchdog: consecutive arm keeps a single retry loop", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  const wd = createSubmitWatchdog({ write: (d) => writes.push(d), timeoutMs: 25 });
  wd.arm();
  advance(t, 10);
  wd.arm();
  advance(t, 24);
  assert.deepEqual(writes, []);
  advance(t, 1);
  wd.noteUserMessage();
  assert.equal(writes.length, 1);
});

test("submit-watchdog: stop clears pending retry loop", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const writes: string[] = [];
  const wd = createSubmitWatchdog({ write: (d) => writes.push(d), timeoutMs: 20 });
  wd.arm();
  wd.stop();
  advance(t, 100);
  assert.deepEqual(writes, []);
});

test("submit-watchdog: write errors are swallowed and retries continue", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  let attempts = 0;
  const wd = createSubmitWatchdog({
    write: () => {
      attempts += 1;
      throw new Error("pty gone");
    },
    timeoutMs: 15,
  });
  wd.arm();
  advance(t, 15);
  advance(t, 15);
  wd.stop();
  assert.equal(attempts, 2);
});
