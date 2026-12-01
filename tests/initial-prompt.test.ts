import { test, type TestContext } from "node:test";
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import {
  INITIAL_PROMPT_ENV,
  INITIAL_PROMPT_FILENAME,
  MAX_INITIAL_PROMPT_BYTES,
  planInitialPrompt,
  type PlanInitialPromptInput,
} from "../src/initial-prompt.js";
import { PROVIDERS } from "../src/provider.js";

function fixture(t: TestContext, content: string | Buffer = "依頼です\n"): {
  root: string;
  sessionDir: string;
  source: string;
  input: (overrides?: Partial<PlanInitialPromptInput>) => PlanInitialPromptInput;
} {
  const root = mkdtempSync(join(tmpdir(), "lictor-initial-prompt-"));
  t.after(() => rmSync(root, { recursive: true, force: true }));
  const sessionDir = join(root, "session");
  mkdirSync(sessionDir);
  const source = join(root, "brief.md");
  writeFileSync(source, content);
  return {
    root,
    sessionDir,
    source,
    input: (overrides = {}) => ({
      env: { [INITIAL_PROMPT_ENV]: source },
      provider: PROVIDERS.claude,
      sessionDir,
      userArgs: [],
      ...overrides,
    }),
  };
}

function reasonOf(input: PlanInitialPromptInput): string {
  const plan = planInitialPrompt(input);
  return plan.kind === "fallback" ? plan.reason : plan.kind;
}

test("initial-prompt: unset or blank env does nothing", (t) => {
  const f = fixture(t);
  assert.deepEqual(planInitialPrompt(f.input({ env: {} })), { kind: "none" });
  assert.deepEqual(
    planInitialPrompt(f.input({ env: { [INITIAL_PROMPT_ENV]: " \x00\x1b " } })),
    { kind: "none" },
  );
});

test("initial-prompt: claude gets a short positional argument pointing at the staged copy", (t) => {
  const body = "一行目\r\n\x1b[31m二行目\x1b[0m \"引用\" & %PATH%\r\n";
  const f = fixture(t, body);
  const plan = planInitialPrompt(f.input());
  assert.equal(plan.kind, "argument");
  if (plan.kind !== "argument") return;
  const staged = join(f.sessionDir, INITIAL_PROMPT_FILENAME);
  assert.equal(plan.stagedPath, staged);
  assert.deepEqual(plan.args, ["--", `次のファイルを読み、その依頼に従ってください: ${staged}`]);
  assert.equal(plan.text, "一行目\n二行目 \"引用\" & %PATH%");
  assert.equal(readFileSync(staged, "utf8"), plan.text);
  assert.ok(!plan.args.join(" ").includes("二行目"), "body must not be put on the command line");
});

test("initial-prompt: appended args stay behind variadic options", (t) => {
  const f = fixture(t);
  const plan = planInitialPrompt(f.input());
  assert.equal(plan.kind, "argument");
  if (plan.kind !== "argument") return;
  const argv = ["--disallowedTools", "AskUserQuestion", ...plan.args];
  assert.equal(argv.indexOf("--"), argv.length - 2);
});

test("initial-prompt: control characters are removed from the env path; BOM is stripped", (t) => {
  const f = fixture(t, Buffer.from("﻿依頼", "utf8"));
  const plan = planInitialPrompt(f.input({ env: { [INITIAL_PROMPT_ENV]: `\x00${f.source}\r\n` } }));
  assert.equal(plan.kind, "argument");
  if (plan.kind === "argument") assert.equal(plan.text, "依頼");
});

test("initial-prompt: path checks fall back with a reason and stage nothing", (t) => {
  const f = fixture(t);
  const withPath = (path: string) => f.input({ env: { [INITIAL_PROMPT_ENV]: path } });
  assert.equal(reasonOf(withPath("brief.md")), "path-not-absolute");
  assert.equal(reasonOf(withPath(join(f.root, "missing.md"))), "file-not-found");
  assert.equal(reasonOf(withPath(f.root)), "not-a-file");
  assert.throws(() => readFileSync(join(f.sessionDir, INITIAL_PROMPT_FILENAME)));
});

test("initial-prompt: content checks reject oversize, non UTF-8 and empty files", (t) => {
  const f = fixture(t);
  writeFileSync(f.source, "a".repeat(MAX_INITIAL_PROMPT_BYTES));
  assert.equal(reasonOf(f.input()), "argument", "limit itself is accepted");
  writeFileSync(f.source, "a".repeat(MAX_INITIAL_PROMPT_BYTES + 1));
  assert.equal(reasonOf(f.input()), "file-too-large");
  writeFileSync(f.source, Buffer.from([0x82, 0xa0]));
  assert.equal(reasonOf(f.input()), "invalid-utf8");
  writeFileSync(f.source, " \r\n\x07\n");
  assert.equal(reasonOf(f.input()), "empty");
});

test("initial-prompt: providers without a declared argument form fall back", (t) => {
  const f = fixture(t);
  for (const name of Object.keys(PROVIDERS).filter((key) => key !== "claude")) {
    assert.equal(reasonOf(f.input({ provider: PROVIDERS[name] })), "provider-unsupported", name);
  }
});

test("initial-prompt: launch conditions that cannot take the argument fall back", (t) => {
  const f = fixture(t);
  assert.equal(reasonOf(f.input({ sessionDir: null })), "session-dir-missing");
  assert.equal(reasonOf(f.input({ userArgs: ["--", "hello"] })), "args-already-end-options");
  assert.equal(reasonOf(f.input({ sessionDir: join(f.root, "100%") })), "unsafe-session-path");
  assert.equal(reasonOf(f.input({ sessionDir: join(f.root, "no-such-dir") })), "stage-failed");
});
