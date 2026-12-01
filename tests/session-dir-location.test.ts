/**
 * 回帰テスト: セッション用フォルダを Ars ワークスペース直下に作り、 ユーザーフォルダ
 * (homedir 配下) には作らないこと。 未 trust のフォルダを `--add-dir` に渡さないこと
 * (actio:69dc1914-38a9-4e5d-9acc-c7ebdabd21cc)。
 *
 * claude の起動引数と作成ファイルを組み立てる本物の関数を、 一時ワークスペースと一時ホームで
 * 実行する。 claude は起動せず、 本物の設定には触れない。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import {
  existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { writeAskMarkerPrompt } from "../src/ask-marker.js";
import { isWorkspaceTrusted, prepareClaudeSessionLaunch } from "../src/claude-session-launch.js";
import { buildLictorHookSettings } from "../src/harness-hook.js";
import { INITIAL_PROMPT_ENV, planInitialPrompt } from "../src/initial-prompt.js";
import { PROVIDERS } from "../src/provider.js";
import { isInsideDirectory, resolveSessionRoot, WORKSPACE_ROOT_ENV_KEYS } from "../src/session-dir.js";
import { openSessionStore, type OpenSessionStoreInput } from "../src/session-store.js";
import { seedTaskProtocolSkill } from "../src/task-relay.js";

function filesUnder(dir: string): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const path = join(dir, entry.name);
    return entry.isDirectory() ? filesUnder(path) : [path];
  });
}

/** 一時ワークスペースと、 その外にある一時ホーム。 */
function fixture(trusted = true) {
  const base = mkdtempSync(join(tmpdir(), "lictor-session-dir-"));
  const workspace = join(base, "workspace");
  const home = join(base, "home");
  mkdirSync(workspace);
  mkdirSync(home);
  const claudeJson = join(base, "claude.json");
  const projects = trusted ? { [workspace.replace(/\\/g, "/")]: { hasTrustDialogAccepted: true } } : {};
  writeFileSync(claudeJson, JSON.stringify({ projects }), "utf8");
  const input = (overrides: Partial<OpenSessionStoreInput> = {}): OpenSessionStoreInput => ({
    sessionId: "lictor-test",
    strategy: "claude-add-dir",
    env: { LUDIARS_ROOT: workspace },
    cwd: workspace,
    home,
    claudeJsonPath: claudeJson,
    ...overrides,
  });
  return { base, workspace, home, claudeJson, input, remove: () => rmSync(base, { recursive: true, force: true }) };
}

test("session dir: every session file is created under the workspace, none under the user home", () => {
  const f = fixture();
  try {
    const store = openSessionStore(f.input());
    assert.equal(store.problem, null);
    const injector = store.injector;
    assert.ok(injector);
    assert.equal(injector.sessionDir, join(f.workspace, ".lictor", "sessions", "lictor-test"));

    seedTaskProtocolSkill(injector);
    const request = join(f.base, "request.md");
    writeFileSync(request, "依頼", "utf8");
    const prompt = planInitialPrompt({
      env: { [INITIAL_PROMPT_ENV]: request },
      provider: PROVIDERS.claude,
      sessionDir: injector.sessionDir,
      userArgs: [],
    });
    assert.equal(prompt.kind, "argument");
    const askMarker = writeAskMarkerPrompt(injector.sessionDir);
    const launch = prepareClaudeSessionLaunch({
      sessionDir: injector.sessionDir,
      addSessionDir: store.addSessionDir,
      userArgs: ["--model", "x"],
      hooks: () => buildLictorHookSettings(null, join(f.workspace, "state")),
    });
    const settings = join(injector.sessionDir, "lictor-hook-settings.json");
    assert.deepEqual(launch.args, ["--add-dir", injector.sessionDir, "--model", "x", "--settings", settings]);
    assert.equal(launch.hooksWired, true);

    const paths = [injector.sessionDir, injector.skillsDir, askMarker, settings,
      prompt.kind === "argument" ? prompt.stagedPath : ""];
    for (const path of paths) {
      assert.ok(isInsideDirectory(path, f.workspace), path);
      assert.equal(isInsideDirectory(path, f.home), false, path);
    }
    assert.deepEqual(filesUnder(f.home), []);
    // ワークスペースの .gitignore には触れず、 .lictor 自身で追跡対象から外す。
    assert.equal(readFileSync(join(f.workspace, ".lictor", ".gitignore"), "utf8"), "*\n");
    assert.equal(existsSync(join(f.workspace, ".gitignore")), false);
    injector.cleanup();
    assert.equal(existsSync(injector.sessionDir), false);
  } finally {
    f.remove();
  }
});

test("session dir: an untrusted workspace is never passed with --add-dir, and nothing is written to trust it", () => {
  const f = fixture(false);
  try {
    const before = readFileSync(f.claudeJson, "utf8");
    const store = openSessionStore(f.input());
    assert.equal(store.problem, "workspace-untrusted");
    assert.equal(store.addSessionDir, false);
    assert.ok(store.injector);
    const launch = prepareClaudeSessionLaunch({
      sessionDir: store.injector.sessionDir,
      addSessionDir: store.addSessionDir,
      userArgs: ["--model", "x"],
      hooks: null,
    });
    assert.deepEqual(launch.args, ["--model", "x"]);
    assert.equal(readFileSync(f.claudeJson, "utf8"), before);
  } finally {
    f.remove();
  }
});

test("session dir: unresolved or user-home workspaces get no session folder and no fallback", () => {
  const f = fixture();
  try {
    const inHome = join(f.home, "workspace");
    mkdirSync(inHome);
    const cases: Array<[NodeJS.ProcessEnv, string]> = [
      [{}, "workspace-root-unresolved"],
      [{ LUDIARS_ROOT: "relative/root" }, "workspace-root-not-absolute"],
      [{ LUDIARS_ROOT: join(f.base, "missing") }, "workspace-root-missing"],
      [{ LUDIARS_ROOT: f.home }, "workspace-root-in-user-home"],
      [{ LUDIARS_ROOT: inHome }, "workspace-root-in-user-home"],
    ];
    for (const [env, reason] of cases) {
      const store = openSessionStore(f.input({ env, cwd: f.base }));
      assert.deepEqual(store, { injector: null, addSessionDir: false, problem: reason });
    }
    assert.deepEqual(filesUnder(f.home), []);
    assert.equal(existsSync(join(f.base, ".lictor")), false);
  } finally {
    f.remove();
  }
});

test("session dir: a folder that cannot be created is reported", () => {
  const f = fixture();
  try {
    writeFileSync(join(f.workspace, ".lictor"), "not a directory", "utf8");
    assert.equal(openSessionStore(f.input()).problem, "session-dir-create-failed");
  } finally {
    f.remove();
  }
});

test("workspace root: env order, then the harness-guard ancestor of cwd", () => {
  const f = fixture();
  try {
    for (const key of WORKSPACE_ROOT_ENV_KEYS) {
      const found = resolveSessionRoot({ env: { [key]: f.workspace }, cwd: f.base, home: f.home });
      assert.equal(found.ok && found.workspaceRoot, resolve(f.workspace), key);
    }
    const first = resolveSessionRoot({
      env: { ARS_ROOT: f.base, LUDIARS_ROOT: f.workspace }, cwd: f.base, home: f.home,
    });
    assert.equal(first.ok && first.workspaceRoot, resolve(f.workspace));

    mkdirSync(join(f.workspace, ".claude", "hooks"), { recursive: true });
    writeFileSync(join(f.workspace, ".claude", "hooks", "harness-guard.mjs"), "", "utf8");
    const repo = join(f.workspace, "Repo", "src");
    mkdirSync(repo, { recursive: true });
    const walked = resolveSessionRoot({ env: {}, cwd: repo, home: f.home });
    assert.equal(walked.ok && walked.workspaceRoot, resolve(f.workspace));
  } finally {
    f.remove();
  }
});

test("workspace trust: only the accepted workspace root counts", () => {
  const f = fixture(false);
  try {
    const write = (projects: unknown) => writeFileSync(f.claudeJson, JSON.stringify({ projects }), "utf8");
    const key = f.workspace.replace(/\\/g, "/");
    write({ [`${key}/Repo`]: { hasTrustDialogAccepted: true }, [key]: { hasTrustDialogAccepted: false } });
    assert.equal(isWorkspaceTrusted(f.workspace, f.claudeJson), false);
    write({ [`${key}/`.replace(/\/$/, "")]: { hasTrustDialogAccepted: true } });
    assert.equal(isWorkspaceTrusted(f.workspace, f.claudeJson), true);
    writeFileSync(f.claudeJson, "{broken", "utf8");
    assert.equal(isWorkspaceTrusted(f.workspace, f.claudeJson), false);
    assert.equal(isWorkspaceTrusted(f.workspace, join(f.base, "none.json")), false);
  } finally {
    f.remove();
  }
});

test("source guard: tests never build a session folder without an explicit root", () => {
  const tests = fileURLToPath(new URL(".", import.meta.url));
  for (const entry of readdirSync(tests, { withFileTypes: true })) {
    if (!entry.isFile() || !/\.(ts|mjs)$/.test(entry.name)) continue;
    const text = readFileSync(join(tests, entry.name), "utf8");
    for (const call of text.matchAll(/new SkillInjector\(([\s\S]*?)\)[;,]/g)) {
      assert.match(call[1], /sessionsRoot/, entry.name);
    }
  }
});

test("source guard: session paths never come from the user home", () => {
  const src = fileURLToPath(new URL("../src", import.meta.url));
  for (const name of ["session-dir.ts", "session-store.ts", "skill-injector.ts", "claude-session-launch.ts"]) {
    assert.doesNotMatch(readFileSync(join(src, name), "utf8"), /\bhomedir\s*\(|node:os/, name);
  }
  for (const file of filesUnder(src)) {
    const text = readFileSync(file, "utf8");
    assert.doesNotMatch(text, /["']\.claude["'],\s*["']lictor["']/, file);
    // --add-dir を組み立ててよいのは trust を確かめる 1 か所だけ。
    if (!file.endsWith("claude-session-launch.ts")) {
      assert.doesNotMatch(text, /["'`]--add-dir(=[^"'`\s]*)?["'`]\s*[,\])+]/, file);
    }
  }
});
