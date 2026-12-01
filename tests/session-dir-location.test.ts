/**
 * 回帰テスト: セッション用フォルダを `~/.claude` の下に作らず、 `--add-dir` で渡さないこと
 * (actio:69dc1914-38a9-4e5d-9acc-c7ebdabd21cc)。
 *
 * claude の起動引数と作成ファイルを組み立てる本物の関数を一時ホームで実行する。
 * claude は起動せず、 本物の `~/.claude` には触れない。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { isAbsolute, join, relative, sep } from "node:path";
import { fileURLToPath } from "node:url";
import { writeAskMarkerPrompt } from "../src/ask-marker.js";
import {
  claudeReadRule,
  prepareClaudeSessionLaunch,
  type ClaudeSessionLaunchInput,
} from "../src/claude-session-launch.js";
import { buildLictorHookSettings } from "../src/harness-hook.js";
import { INITIAL_PROMPT_ENV, planInitialPrompt } from "../src/initial-prompt.js";
import { LIVE_SKILLS, seedLiveSkills } from "../src/live-skills.js";
import { PROVIDERS } from "../src/provider.js";
import { lictorSessionsRoot } from "../src/session-dir.js";
import { SkillInjector } from "../src/skill-injector.js";
import { seedTaskProtocolSkill } from "../src/task-relay.js";

function isInside(path: string, parent: string): boolean {
  const rel = relative(parent, path);
  return rel === "" || (!isAbsolute(rel) && rel !== ".." && !rel.startsWith(`..${sep}`));
}

function filesUnder(dir: string): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const path = join(dir, entry.name);
    return entry.isDirectory() ? filesUnder(path) : [path];
  });
}

/** wrap.ts が claude 起動時に行うのと同じ順で、 引数とセッション用ファイルを作る。 */
function launchInTempHome(overrides: Partial<ClaudeSessionLaunchInput> = {}) {
  const home = mkdtempSync(join(tmpdir(), "lictor-launch-"));
  const injector = new SkillInjector("lictor-test", "claude-plugin-dir", { homeRoot: home });
  seedLiveSkills(injector);
  seedTaskProtocolSkill(injector);
  const request = join(home, "request.md");
  writeFileSync(request, "依頼", "utf8");
  const initialPrompt = planInitialPrompt({
    env: { [INITIAL_PROMPT_ENV]: request },
    provider: PROVIDERS.claude,
    sessionDir: injector.sessionDir,
    userArgs: [],
  });
  const askMarkerPath = writeAskMarkerPrompt(injector.sessionDir);
  const launch = prepareClaudeSessionLaunch({
    sessionDir: injector.sessionDir,
    pluginDir: injector.pluginDir,
    userArgs: ["--model", "x"],
    hooks: () => buildLictorHookSettings(null, join(home, "state")),
    ...overrides,
  });
  assert.equal(initialPrompt.kind, "argument");
  return { home, injector, launch, askMarkerPath, initialPrompt };
}

test("session dir: nothing is created under ~/.claude", () => {
  const { home, injector, launch, askMarkerPath, initialPrompt } = launchInTempHome();
  try {
    const claudeHome = join(home, ".claude");
    assert.equal(existsSync(claudeHome), false);
    assert.equal(isInside(lictorSessionsRoot(homedir()), join(homedir(), ".claude")), false);
    assert.ok(isInside(injector.sessionDir, lictorSessionsRoot(home)));

    const settingsPath = launch.args[launch.args.indexOf("--settings") + 1];
    const stagedPath = initialPrompt.kind === "argument" ? initialPrompt.stagedPath : "";
    for (const path of [injector.pluginDir, injector.skillsDir, settingsPath, askMarkerPath, stagedPath]) {
      assert.ok(isInside(path, injector.sessionDir), path);
      assert.equal(isInside(path, claudeHome), false, path);
    }
    for (const skill of LIVE_SKILLS) {
      assert.ok(existsSync(join(injector.skillsDir, skill.name, "SKILL.md")), skill.name);
    }
    for (const file of filesUnder(home)) assert.equal(isInside(file, claudeHome), false, file);
  } finally {
    rmSync(home, { recursive: true, force: true });
  }
});

test("claude launch args: the new session folder is never passed with --add-dir", () => {
  const { home, injector, launch, initialPrompt } = launchInTempHome();
  try {
    const all = [...launch.args, ...(initialPrompt.kind === "argument" ? initialPrompt.args : [])];
    assert.equal(all.some((a) => a === "--add-dir" || a.startsWith("--add-dir=")), false);
    assert.deepEqual(launch.args, [
      "--plugin-dir", injector.pluginDir,
      "--model", "x",
      "--settings", join(injector.sessionDir, "lictor-hook-settings.json"),
    ]);
    const settings = JSON.parse(readFileSync(launch.args.at(-1) as string, "utf8"));
    assert.deepEqual(settings.permissions, { allow: [claudeReadRule(injector.sessionDir)] });
    // 追加フォルダを設定ファイル経由でも渡さない。
    assert.equal(settings.permissions.additionalDirectories, undefined);
    assert.ok(settings.hooks.SessionStart);
    assert.equal(launch.hooksWired, true);
  } finally {
    rmSync(home, { recursive: true, force: true });
  }
});

test("claude launch args: without hooks the read rule is still granted", () => {
  const { home, launch } = launchInTempHome({ hooks: null, userArgs: [] });
  try {
    const settings = JSON.parse(readFileSync(launch.args.at(-1) as string, "utf8"));
    assert.deepEqual(Object.keys(settings), ["permissions"]);
    assert.equal(launch.hooksWired, false);
  } finally {
    rmSync(home, { recursive: true, force: true });
  }
});

test("claude launch args: without hooks a caller's --settings is left alone", () => {
  for (const userArgs of [["--settings", "mine.json"], ["--settings={}"]]) {
    const { home, injector, launch } = launchInTempHome({ hooks: null, userArgs });
    try {
      assert.deepEqual(launch.args, ["--plugin-dir", injector.pluginDir, ...userArgs]);
    } finally {
      rmSync(home, { recursive: true, force: true });
    }
  }
});

test("claude launch args: a settings write failure keeps the plugin and reports why", () => {
  const { home, launch } = launchInTempHome({ sessionDir: join(tmpdir(), "lictor-no-such", "dir") });
  try {
    assert.equal(launch.args.includes("--settings"), false);
    assert.equal(launch.hooksWired, false);
    assert.ok(launch.settingsError);
  } finally {
    rmSync(home, { recursive: true, force: true });
  }
});

test("claudeReadRule: absolute paths in claude's rule syntax", () => {
  assert.equal(claudeReadRule("C:\\Users\\a\\.lictor\\sessions\\s"), "Read(//c/Users/a/.lictor/sessions/s/**)");
  assert.equal(claudeReadRule("/home/a/.lictor/sessions/s/"), "Read(//home/a/.lictor/sessions/s/**)");
});

test("source guard: no module builds an --add-dir argument or a ~/.claude session path", () => {
  const src = fileURLToPath(new URL("../src", import.meta.url));
  for (const file of filesUnder(src)) {
    const text = readFileSync(file, "utf8");
    assert.doesNotMatch(text, /["'`]--add-dir(=[^"'`\s]*)?["'`]\s*[,\])+]/, file);
    assert.doesNotMatch(text, /["']\.claude["'],\s*["']lictor["']/, file);
  }
});
