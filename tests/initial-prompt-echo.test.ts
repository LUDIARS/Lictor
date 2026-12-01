import { test } from "node:test";
import assert from "node:assert/strict";
import { createInitialPromptEchoFilter } from "../src/initial-prompt-echo.js";
import { createStartupInjectGate } from "../src/startup-inject-gate.js";

type Delivered = Array<[string, string | null | undefined]>;

function makeFilter(deliveredText: string | null) {
  const forwarded: Delivered = [];
  const filter = createInitialPromptEchoFilter({
    deliveredText,
    forward: (text, source) => forwarded.push([text, source]),
  });
  return { filter, forwarded };
}

test("initial-prompt-echo: drops the argument-delivered body once, then lets a resend through", () => {
  const { filter, forwarded } = makeFilter("依頼文\n二行目");
  filter.submit("依頼文\r\n二行目\r\n", "auto:repo-agent");
  assert.deepEqual(forwarded, []);
  filter.submit("依頼文\n二行目", "auto:repo-agent");
  assert.deepEqual(forwarded, [["依頼文\n二行目", "auto:repo-agent"]]);
});

test("initial-prompt-echo: other injects pass and do not use up the suppression", () => {
  const { filter, forwarded } = makeFilter("依頼文");
  filter.submit("別の指示", "s1");
  filter.submit("依頼文 追記あり", "s2");
  filter.submit("依頼文", "s3");
  assert.deepEqual(forwarded, [["別の指示", "s1"], ["依頼文 追記あり", "s2"]]);
});

test("initial-prompt-echo: without an argument delivery everything passes", () => {
  const { filter, forwarded } = makeFilter(null);
  filter.submit("依頼文", "s");
  filter.submit("", null);
  assert.deepEqual(forwarded, [["依頼文", "s"], ["", null]]);
  assert.equal(filter.isDelivered(""), false);
});

test("initial-prompt-echo: the same body never reaches the startup inject gate", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout", "setInterval"] });
  const typed: Delivered = [];
  const gate = createStartupInjectGate({
    deliver: (text, source) => typed.push([text, source]),
    isBooted: () => true,
    settleMs: 10,
    pollMs: 1,
    providerName: "claude",
  });
  const filter = createInitialPromptEchoFilter({ deliveredText: "依頼文", forward: gate.submit });
  filter.submit("依頼文", "auto:repo-agent");
  filter.submit("プロジェクトを確認してください", "auto:project");
  gate.noteOutput("x");
  for (let i = 0; i < 50; i += 1) t.mock.timers.tick(1);
  assert.deepEqual(typed, [["プロジェクトを確認してください", "auto:project"]]);
  gate.stop();
});
