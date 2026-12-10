/**
 * bridge attach (spec/feature/bridge-session-attach.md) の純粋部分の回帰テスト。
 *
 * Remote Control が起こした headless claude に Lictor を後付けする判定・登録ファイル・
 * 郵便受け (ファイル)・hook 出力・引数を、 一時ワークスペースと一時ホームで確かめる。
 * claude も Concordia も起動しない。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { decideAttach } from "../src/attach/attach-policy.js";
import { buildAttachArgs, parseAttachArgs } from "../src/attach/attach-args.js";
import {
  DELIVERED_KEEP, MAIL_ITEM_MAX_CHARS, mailboxPaths, postMail, prepareMailbox, removeMailbox, takeMail,
  type MailboxPaths,
} from "../src/attach/attach-mailbox.js";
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
import { resolveAttachRuntime, splitCommandLine } from "../src/attach/attach-runtime.js";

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
      transcriptPath: "E:/t.jsonl", environmentKind: "bridge", model: null,
    });
  }
  const withModel = decideAttach(BRIDGE_ENV, { ...input, model: "claude-opus-5-5" }, "x");
  assert.equal(withModel.attach && withModel.target.model, "claude-opus-5-5");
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
    transcriptPath: "E:/t.jsonl", environmentKind: "bridge", model: "claude-opus-5-5",
  };
  const args = buildAttachArgs(target);
  assert.equal(args[0], "attach");
  assert.deepEqual(parseAttachArgs(args.slice(1)), target);
  assert.throws(() => parseAttachArgs(["--claude-pid", "1", "--cwd", "x"]));
  assert.throws(() => parseAttachArgs(["--claude-session-id", SID, "--claude-pid", "0", "--cwd", "x"]));
  assert.throws(() => parseAttachArgs(["--unknown", "1"]));
});

function mailbox(root: string): MailboxPaths {
  const paths = mailboxPaths(root, SID)!;
  prepareMailbox(paths);
  return paths;
}

test("郵便受け: 1 件 1 ファイルで置き、 届いた順に取り出して delivered へ移す", () => {
  const box = sandbox();
  try {
    const paths = mailbox(box.workspace);
    assert.equal(mailboxPaths(box.workspace, "../x"), null);
    assert.equal(postMail(paths, "   ", "x"), false);
    postMail(paths, "a", "s1", new Date(1_000));
    postMail(paths, "b", null, new Date(2_000));
    assert.equal(readdirSync(paths.inbox).length, 2);
    const drained = takeMail(paths);
    assert.deepEqual(drained.items.map((item) => [item.text, item.source]), [["a", "s1"], ["b", null]]);
    assert.equal(drained.dropped, 0);
    assert.equal(readdirSync(paths.inbox).length, 0);
    assert.equal(readdirSync(paths.delivered).length, 2, "取り出した分は delivered に残る");
    assert.deepEqual(takeMail(paths), { items: [], dropped: 0 }, "二度は渡さない");
  } finally {
    box.cleanup();
  }
});

test("郵便受け: 上限を超えた古いものは捨て、 捨てた数を次の 1 件に記す", () => {
  const box = sandbox();
  try {
    const paths = mailbox(box.workspace);
    postMail(paths, "a", null, new Date(1_000), 2);
    postMail(paths, "b", null, new Date(2_000), 2);
    postMail(paths, "c", null, new Date(3_000), 2);
    postMail(paths, "x".repeat(MAIL_ITEM_MAX_CHARS + 10), null, new Date(4_000), 2);
    const drained = takeMail(paths);
    assert.equal(drained.items[0].text, "c");
    assert.ok(drained.items[1].text.endsWith("…(truncated)"));
    assert.equal(drained.dropped, 2);
  } finally {
    box.cleanup();
  }
});

test("郵便受け: 壊れたファイルは渡さず、 delivered は直近だけ残し、 片付けで消える", () => {
  const box = sandbox();
  try {
    const paths = mailbox(box.workspace);
    writeFileSync(join(paths.inbox, "0000000000001-1-1.json"), "{broken", "utf8");
    writeFileSync(join(paths.inbox, "note.txt"), "ignored", "utf8");
    postMail(paths, "ok", null, new Date(5_000));
    assert.deepEqual(takeMail(paths).items.map((item) => item.text), ["ok"]);
    for (let i = 0; i < DELIVERED_KEEP + 5; i++) postMail(paths, `m${i}`, null, new Date(10_000 + i));
    takeMail(paths);
    assert.equal(readdirSync(paths.delivered).length, DELIVERED_KEEP);
    removeMailbox(paths);
    assert.equal(existsSync(paths.root), false);
  } finally {
    box.cleanup();
  }
});

test("hook 出力: Stop は継続理由、 それ以外は additionalContext、 空なら null", () => {
  assert.equal(buildDeliveryOutput("Stop", { items: [], dropped: 0 }), null);
  const drain = {
    items: [{ text: "PR を確認して", source: "auto:revisor", received_at: "2026-12-10T00:00:00.000Z" }],
    dropped: 0,
  };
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

test("attach-deliver: 郵便受けのファイルだけを読み、 sidecar には問い合わせない", () => {
  const box = sandbox();
  try {
    const dir = resolveAttachDir({ env: box.env, cwd: box.workspace, home: box.home })!;
    const paths = mailbox(dir);
    const opts = { home: box.home };
    const input = JSON.stringify({ session_id: SID, cwd: box.workspace });
    assert.equal(handleDeliverHook("Stop", input, box.env, box.workspace, opts), null, "空なら何も出さない");
    postMail(paths, "Revisor: Test OK", "auto:revisor");
    assert.equal(handleDeliverHook("Stop", input, { ...box.env, LICTOR_PID: "1" }, box.workspace, opts), null,
      "pty ラップ配下では読まない");
    assert.equal(handleDeliverHook("PreToolUse", input, box.env, box.workspace, opts), null);
    const out = JSON.parse(handleDeliverHook("Stop", input, box.env, box.workspace, opts)!);
    assert.equal(out.decision, "block");
    assert.match(out.reason, /Revisor: Test OK/);
    assert.equal(handleDeliverHook("Stop", input, box.env, box.workspace, opts), null, "二度は渡さない");
    postMail(paths, "via env", null);
    const viaEnv = handleDeliverHook("PostToolUse", "", { ...box.env, CLAUDE_CODE_SESSION_ID: SID },
      box.workspace, opts);
    assert.match(viaEnv!, /via env/, "hook 入力が無くても env の session id で引く");
  } finally {
    box.cleanup();
  }
});

test("isPidAlive: 自分は生存、 不正な pid は死亡扱い", () => {
  assert.equal(isPidAlive(process.pid), true);
  assert.equal(isPidAlive(0), false);
  assert.equal(isPidAlive(-1), false);
  const eperm = () => { throw Object.assign(new Error("x"), { code: "EPERM" }); };
  assert.equal(isPidAlive(123, eperm as typeof process.kill), true);
});

test("起動コマンドの分解: 引用符で囲まれた空白入りパスを 1 引数にする", () => {
  assert.deepEqual(
    splitCommandLine('"C:\\Program Files\\claude.exe" --print --model claude-opus-5-5 --append="a \\"b\\""'),
    ["C:\\Program Files\\claude.exe", "--print", "--model", "claude-opus-5-5", '--append=a "b"'],
  );
  assert.deepEqual(splitCommandLine('  a  ""  b '), ["a", "", "b"]);
});

test("model / effort: hook 入力 > 起動コマンド、 effort は --effort > CLAUDE_EFFORT", () => {
  const args = ["C:/claude.exe", "--print", "--model", "claude-opus-5-5", "--sdk-url", "https://x"];
  const read = () => args;
  assert.deepEqual(resolveAttachRuntime({ claudePid: 1, hookModel: null, env: { CLAUDE_EFFORT: "high" }, readArgs: read }),
    { model: "claude-opus-5-5", effort: "high" });
  assert.deepEqual(resolveAttachRuntime({ claudePid: 1, hookModel: "claude-sonnet-5-5[1m]", env: {}, readArgs: read }),
    { model: "claude-sonnet-5-5[1m]" });
  assert.deepEqual(resolveAttachRuntime({
    claudePid: 1, hookModel: null, env: { CLAUDE_EFFORT: "high" },
    readArgs: () => ["claude", "--effort=max"],
  }), { effort: "max" });
  assert.deepEqual(resolveAttachRuntime({
    claudePid: 1, hookModel: "bad model!", env: { CLAUDE_EFFORT: "turbo" }, readArgs: () => null,
  }), {}, "形の合わない値は載せない");
});
