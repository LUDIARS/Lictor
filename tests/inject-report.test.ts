import { test } from "node:test";
import assert from "node:assert/strict";
import { setImmediate as flush } from "node:timers/promises";
import {
  createInjectReporter,
  INJECT_DROPPED_KIND,
  injectDropPayload,
} from "../src/inject-report.js";
import type { ConcordiaEventPayload } from "../src/concordia-types.js";

const drop = {
  stage: "delivery", reason: "pty_not_attached", eventType: "session.inject",
  source: "disc\x1b[2Jord", chars: 12,
} as const;

test("inject-report: sends the drop with its reason and a sanitized source", () => {
  const sent: Array<[string, ConcordiaEventPayload]> = [];
  const report = createInjectReporter(() => ({
    sessionId: "lictor-a",
    client: { event: async (id, event) => { sent.push([id, event]); } },
  }), "claude");
  report(INJECT_DROPPED_KIND, injectDropPayload(drop));
  assert.deepEqual(sent, [["lictor-a", {
    kind: "lictor.inject.dropped",
    payload: {
      stage: "delivery", reason: "pty_not_attached", event_type: "session.inject",
      source: "disc[2Jord", chars: 12, provider: "claude",
    },
  }]]);
});

test("inject-report: degrades to a log line when Concordia is missing or failing", async () => {
  const log: string[] = [];
  createInjectReporter(() => null, "claude", (m) => log.push(m))(INJECT_DROPPED_KIND, {});
  createInjectReporter(() => ({
    sessionId: "lictor-a",
    client: { event: async () => { throw new Error("offline"); } },
  }), "claude", (m) => log.push(m))(INJECT_DROPPED_KIND, {});
  await flush();
  assert.deepEqual(log, ["failed to report lictor.inject.dropped to Concordia: offline"]);
});
