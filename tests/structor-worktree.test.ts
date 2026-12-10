/**
 * Structor の worktree 操作 (spec/feature/structor-worktree.md) の純粋部分の回帰テスト。
 * Structor 自体は起動せず、 exec を差し替えて終了コードと出力の分類を確かめる。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { parseWorktreeRequest, structorArgs } from "../src/structor/worktree-request.js";
import {
  classifyStructorOutput, httpStatusFor, resolveStructorPath, runStructor, type ExecFn,
} from "../src/structor/structor-runner.js";
import { buildWorktreeCliRequest } from "../src/structor/worktree-cli-args.js";

const REPO = "E:\\Document\\Ars\\Lictor";
const WT = "E:/Document/Ars/.worktrees/Li-x";

test("parseWorktreeRequest accepts each op with absolute paths", () => {
  assert.deepEqual(parseWorktreeRequest({ op: "add", repo: REPO, path: WT, branch: "feat/x-1" }),
    { ok: true, value: { op: "add", repo: REPO, path: WT, branch: "feat/x-1" } });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: WT }), { ok: true, value: { op: "remove", path: WT } });
  assert.deepEqual(parseWorktreeRequest({ op: "prune", repo: "/home/u/repo" }), { ok: true, value: { op: "prune", repo: "/home/u/repo" } });
  assert.deepEqual(parseWorktreeRequest({ op: "link-deps", worktree: WT }), { ok: true, value: { op: "link-deps", worktree: WT } });
  assert.deepEqual(parseWorktreeRequest({ op: "branch-remove", repo: REPO, branch: "feat/x" }),
    { ok: true, value: { op: "branch-remove", repo: REPO, branch: "feat/x" } });
});

test("parseWorktreeRequest refuses malformed requests", () => {
  assert.deepEqual(parseWorktreeRequest(null), { ok: false, error: "invalid_body" });
  assert.deepEqual(parseWorktreeRequest([]), { ok: false, error: "invalid_body" });
  assert.deepEqual(parseWorktreeRequest({ op: "reset" }), { ok: false, error: "unknown_op" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: WT, force: true }), { ok: false, error: "unexpected_field" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove" }), { ok: false, error: "invalid_path" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: "relative/dir" }), { ok: false, error: "invalid_path" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: "--force" }), { ok: false, error: "invalid_path" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: `${WT}\n` }), { ok: false, error: "invalid_path" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: `E:/a\u0000b` }), { ok: false, error: "invalid_path" });
  assert.deepEqual(parseWorktreeRequest({ op: "remove", path: `E:/${"a".repeat(1100)}` }), { ok: false, error: "invalid_path" });
  for (const branch of ["-D", "a..b", "feat/", "x.lock", "a//b", "bad branch", "", 1]) {
    assert.deepEqual(parseWorktreeRequest({ op: "add", repo: REPO, path: WT, branch }), { ok: false, error: "invalid_branch" }, String(branch));
  }
});

test("structorArgs always asks for JSON and maps each op", () => {
  assert.deepEqual(structorArgs({ op: "add", repo: REPO, path: WT, branch: "b" }), ["--json", "worktree", "add", REPO, WT, "b"]);
  assert.deepEqual(structorArgs({ op: "remove", path: WT }), ["--json", "worktree", "remove", WT]);
  assert.deepEqual(structorArgs({ op: "prune", repo: REPO }), ["--json", "worktree", "prune", REPO]);
  assert.deepEqual(structorArgs({ op: "link-deps", worktree: WT }), ["--json", "link-deps", WT]);
  assert.deepEqual(structorArgs({ op: "branch-remove", repo: REPO, branch: "b" }), ["--json", "branch", "remove", REPO, "b"]);
});

test("classifyStructorOutput maps exit codes and JSON", () => {
  const done = classifyStructorOutput({ code: 0, stderr: "",
    stdout: '{"ok":true,"operation":"worktree prune","result":{"pruned":""}}\n' });
  assert.deepEqual(done, { status: "done", exit_code: 0, operation: "worktree prune", result: { pruned: "" } });
  assert.equal(httpStatusFor(done), 200);

  const refused = classifyStructorOutput({ code: 3, stderr: "",
    stdout: '{"ok":false,"error":{"code":"worktree_in_use","message":"bash.exe works inside"}}' });
  assert.deepEqual(refused, { status: "refused", exit_code: 3, error: { code: "worktree_in_use", message: "bash.exe works inside" } });
  assert.equal(httpStatusFor(refused), 409);

  const usage = classifyStructorOutput({ code: 2, stderr: "", stdout: '{"ok":false,"error":{"code":"usage","message":"x"}}' });
  assert.equal(usage.status, "usage");
  assert.equal(httpStatusFor(usage), 400);

  const broken = classifyStructorOutput({ code: 0, stdout: "not json", stderr: "boom" });
  assert.equal(broken.status, "error");
  assert.equal(broken.error?.code, "unreadable_output");
  assert.equal(httpStatusFor(broken), 502);

  const missing = classifyStructorOutput({ code: null, stdout: "", stderr: "", spawnError: "ENOENT" });
  assert.equal(missing.status, "unavailable");
  assert.equal(httpStatusFor(missing), 503);

  const timedOut = classifyStructorOutput({ code: null, stdout: "", stderr: "", spawnError: "ETIMEDOUT" });
  assert.equal(timedOut.status, "error");
  assert.equal(timedOut.error?.code, "structor_outcome_unknown");
});

test("resolveStructorPath prefers LICTOR_STRUCTOR_BIN, then LOCALAPPDATA on Windows", () => {
  assert.equal(resolveStructorPath({ LICTOR_STRUCTOR_BIN: "C:/x/structor.exe", LOCALAPPDATA: "C:/L" }, "win32"), "C:/x/structor.exe");
  assert.match(resolveStructorPath({ LOCALAPPDATA: "C:\\Users\\u\\AppData\\Local" }, "win32") ?? "", /Structor[\\/]bin[\\/]structor\.exe$/);
  assert.equal(resolveStructorPath({}, "win32"), null);
  assert.equal(resolveStructorPath({ LOCALAPPDATA: "/x" }, "linux"), null);
});

test("runStructor passes args through without a shell and reports a missing binary", async () => {
  const calls: Array<{ file: string; args: string[] }> = [];
  const exec: ExecFn = async (file, args) => {
    calls.push({ file, args });
    return { code: 0, stdout: '{"ok":true,"operation":"worktree remove","result":{}}', stderr: "" };
  };
  const outcome = await runStructor(["--json", "worktree", "remove", WT], { env: { LICTOR_STRUCTOR_BIN: "S.exe" }, exec });
  assert.equal(outcome.status, "done");
  assert.deepEqual(calls, [{ file: "S.exe", args: ["--json", "worktree", "remove", WT] }]);

  const none = await runStructor(["--json"], { env: {}, platform: "linux", exec });
  assert.equal(none.status, "unavailable");
  assert.equal(none.error?.code, "structor_not_configured");
  assert.equal(calls.length, 1);
});

test("buildWorktreeCliRequest resolves relative paths from the caller's cwd", () => {
  const cwd = process.platform === "win32" ? "E:\\Document\\Ars" : "/work/ars";
  const add = buildWorktreeCliRequest(["add", "Lictor", ".worktrees/Li-x", "feat/x"], cwd);
  assert.equal(add?.op, "add");
  assert.ok(add && add.op === "add" && add.repo.endsWith("Lictor") && add.branch === "feat/x");
  assert.equal(parseWorktreeRequest(add).ok, true);
  assert.equal(buildWorktreeCliRequest(["remove"], cwd), null);
  assert.equal(buildWorktreeCliRequest(["remove", "a", "b"], cwd), null);
  assert.equal(buildWorktreeCliRequest(["nuke", "a"], cwd), null);
  assert.equal(buildWorktreeCliRequest([], cwd), null);
});
