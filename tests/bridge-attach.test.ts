/**
 * bridge attach (spec/feature/bridge-session-attach.md) の純粋部分の回帰テスト。
 *
 * Remote Control が起こした headless claude に Lictor を後付けする判定・登録ファイル・
 * 受信箱・hook 出力・引数を、 一時ワークスペースと一時ホームで確かめる。
 * claude も Concordia も起動しない。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { decideAttach } from "../src/attach/attach-policy.js";
import { buildAttachArgs, parseAttachArgs } from "../src/attach/attach-args.js";
import { AttachInbox, INBOX_ITEM_MAX_CHARS } from "../src/attach/attach-inbox.js";
import { buildDeliveryOutput } from "../src/attach/attach-delivery.js";
import {
  attachRecordPath,
  isPidAlive,
  prepareAttachDir,
  readLiveAttachRecord,
  removeAttachRecord,
  resolveAttachDir,
  writeAttachRecord,
  type AttachRecord,
} from "../src/attach/attach-registry.js";
import { resolveSidecarPort } from "../src/attach/attach-port.js";
import { handleDeliverHook } from "../src/attach/deliver-hook.js";

const SID = "9baed9a2-9e7f-5ed5-ab0d-18d24feda9e9";
const BRIDGE_ENV = { CLAUDE_CODE_ENVIRONMENT_KIND: "bridge", CLAUDE_PID: "4242" };

function sandbox(): { workspace: string; home: string; env: NodeJS.ProcessEnv; cleanup: () => void } {
  const root = mkdtempSync(join(tmpdir(), "lictor-attach-"));
  const workspace = join(root, "ws");
  const home = join(root, "home");
  mkdirSync(workspace, { recursive: true });
  mkdirSync(home, { recursive: true });
  return {
    workspace,
    home,
    env: { LUDIARS_ROOT: workspace },
    cleanup: () => rmSync(root, { recursive: true, force: true }),
  };
}

function record(overrides: Partial<AttachRecord> = {}): AttachRecord {
  return {
    claude_session_id: SID,
    claude_pid: 4242,
    lictor_pid: process.pid,
    port: 51234,
    concordia_session_id: "lictor-abc",
    cwd: "E:/Document",
    started_at: "2026-12-10T00:00:00.000Z",
    ...overrides,
  };
}

test("decideAttach: bridge セッションだけを attach する", () => {
  const input = { session_id: SID, cwd: "E:/Document", transcript_path: "E:/t.jsonl" };
  const yes = decideAttach(BRIDGE_ENV, input, "E:/fallback");
  assert.equal(yes.attach, true);
  if (yes.attach) {
    assert.deepEqual(yes.target, {
      claudeSessionId: SID, claudePid: 4242, cwd: "E:/Document",
      transcriptPath: "E:/t.jsonl", environmentKind: "bridge",
    });
  }
  assert.deepEqual(decideAttach({ ...BRIDGE_ENV, LICTOR_PORT: "1" }, input, "x"),
    { attach: false, reason: "already-wrapped" });
  assert.deepEqual(decideAttach({ ...BRIDGE_ENV, LICTOR_ATTACH: "0" }, input, "x"),
    { attach: false, reason: "disabled" });
  assert.deepEqual(decideAttach({ ...BRIDGE_ENV, LICTOR_DISABLE_CONCORDIA: "1" }, input, "x"),
    { attach: false, reason: "concordia-disabled" });
  assert.deepEqual(decideAttach({ CLAUDE_PID: "4242" }, input, "x"),
    { attach: false, reason: "not-target-kind" });
  assert.deepEqual(decideAttach({ CLAUDE_CODE_ENVIRONMENT_KIND: "bridge" }, input, "x"),
    { attach: false, reason: "no-claude-pid" });
  assert.deepEqual(decideAttach(BRIDGE_ENV, { session_id: "../evil" }, "x"),
    { attach: false, reason: "no-session-id" });
});

test("decideAttach: LICTOR_ATTACH_KINDS と LICTOR_ATTACH=1 で対象を広げられる", () => {
  const input = { session_id: SID };
  const desktop = { CLAUDE_CODE_ENVIRONMENT_KIND: "desktop", CLAUDE_PID: "7" };
  assert.equal(decideAttach(desktop, input, "x").attach, false);
  assert.equal(decideAttach({ ...desktop, LICTOR_ATTACH_KINDS: "bridge, desktop" }, input, "x").attach, true);
  const forced = decideAttach({ CLAUDE_PID: "7", LICTOR_ATTACH: "1" }, input, "E:/fb");
  assert.equal(forced.attach, true);
  if (forced.attach) assert.equal(forced.target.cwd, "E:/fb");
});

test("attach 引数は組み立てと解釈で往復する", () => {
  const target = {
    claudeSessionId: SID, claudePid: 4242, cwd: "E:/Document",
    transcriptPath: "E:/t.jsonl", environmentKind: "bridge",
  };
  const args = buildAttachArgs(target);
  assert.equal(args[0], "attach");
  assert.deepEqual(parseAttachArgs(args.slice(1)), target);
  assert.throws(() => parseAttachArgs(["--claude-pid", "1", "--cwd", "x"]));
  assert.throws(() => parseAttachArgs(["--claude-session-id", SID, "--claude-pid", "0", "--cwd", "x"]));
  assert.throws(() => parseAttachArgs(["--unknown", "1"]));
});

test("受信箱: 積んだ順に取り出し、 上限を超えた古いものは数えて捨てる", () => {
  const inbox = new AttachInbox(2);
  assert.equal(inbox.push("   ", "x"), false);
  inbox.push("a", "s1");
  inbox.push("b", "s2");
  inbox.push("c", null);
  const drained = inbox.drain();
  assert.deepEqual(drained.items.map((item) => item.text), ["b", "c"]);
  assert.equal(drained.dropped, 1);
  assert.deepEqual(inbox.drain(), { items: [], dropped: 0 });
  inbox.push("x".repeat(INBOX_ITEM_MAX_CHARS + 10), null);
  assert.ok(inbox.drain().items[0].text.endsWith("…(truncated)"));
});

test("hook 出力: Stop は継続理由、 それ以外は additionalContext、 空なら null", () => {
  const inbox = new AttachInbox();
  assert.equal(buildDeliveryOutput("Stop", inbox.drain()), null);
  inbox.push("PR を確認して", "auto:revisor");
  const drain = inbox.drain();
  const stop = buildDeliveryOutput("Stop", drain) as { decision: string; reason: string };
  assert.equal(stop.decision, "block");
  assert.match(stop.reason, /PR を確認して/);
  assert.match(stop.reason, /source=auto:revisor/);
  const post = buildDeliveryOutput("PostToolUse", drain) as {
    hookSpecificOutput: { hookEventName: string; additionalContext: string };
  };
  assert.equal(post.hookSpecificOutput.hookEventName, "PostToolUse");
  assert.match(post.hookSpecificOutput.additionalContext, /PR を確認して/);
});

test("登録ファイル: ワークスペース直下に置き、 生きている自分の記録だけを使う", () => {
  const box = sandbox();
  try {
    const dir = resolveAttachDir({ env: box.env, cwd: box.workspace, home: box.home });
    assert.equal(dir, join(box.workspace, ".lictor", "attached"));
    assert.equal(resolveAttachDir({ env: { LUDIARS_ROOT: box.home }, cwd: box.home, home: box.home }), null,
      "ユーザーフォルダには置かない");
    prepareAttachDir(dir!);
    assert.equal(readFileSync(join(box.workspace, ".lictor", ".gitignore"), "utf8"), "*\n");
    assert.equal(attachRecordPath(dir!, "../x"), null);

    writeAttachRecord(dir!, record());
    assert.deepEqual(readLiveAttachRecord(dir!, SID), record());
    assert.equal(readLiveAttachRecord(dir!, SID, () => false), null, "死んだ attach は無効");

    removeAttachRecord(dir!, SID, process.pid + 1);
    assert.ok(existsSync(attachRecordPath(dir!, SID)!), "他の attach の記録は消さない");
    removeAttachRecord(dir!, SID, process.pid);
    assert.equal(existsSync(attachRecordPath(dir!, SID)!), false);

    writeFileSync(attachRecordPath(dir!, SID)!, "{broken", "utf8");
    assert.equal(readLiveAttachRecord(dir!, SID), null);
  } finally {
    box.cleanup();
  }
});

test("sidecar ポート: LICTOR_PORT が最優先、 無ければ claude session id から引く", () => {
  const box = sandbox();
  try {
    const dir = resolveAttachDir({ env: box.env, cwd: box.workspace, home: box.home })!;
    prepareAttachDir(dir);
    writeAttachRecord(dir, record({ port: 40001 }));
    const base = { cwd: box.workspace, home: box.home };
    assert.equal(resolveSidecarPort({ ...base, env: { ...box.env, LICTOR_PORT: "39999" } }), "39999");
    assert.equal(resolveSidecarPort({ ...base, env: { ...box.env, CLAUDE_CODE_SESSION_ID: SID } }), "40001");
    assert.equal(resolveSidecarPort({ ...base, env: box.env, claudeSessionId: SID }), "40001");
    assert.equal(resolveSidecarPort({ ...base, env: box.env }), null, "session id を推測しない");
    assert.equal(resolveSidecarPort({ ...base, env: { ...box.env, CLAUDE_CODE_SESSION_ID: "other" } }), null);
  } finally {
    box.cleanup();
  }
});

test("attach-deliver: pty ラップ配下と対象外 event では何もしない", async () => {
  assert.equal(await handleDeliverHook("Stop", "{}", { LICTOR_PID: "1", LICTOR_PORT: "1" }, "."), null);
  assert.equal(await handleDeliverHook("PreToolUse", "{}", {}, "."), null);
  assert.equal(await handleDeliverHook("Stop", "not json", {}, "."), null);
});

test("isPidAlive: 自分は生存、 不正な pid は死亡扱い", () => {
  assert.equal(isPidAlive(process.pid), true);
  assert.equal(isPidAlive(0), false);
  assert.equal(isPidAlive(-1), false);
  const eperm = () => { throw Object.assign(new Error("x"), { code: "EPERM" }); };
  assert.equal(isPidAlive(123, eperm as typeof process.kill), true);
});
