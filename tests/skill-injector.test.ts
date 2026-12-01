import { test } from "node:test";
import assert from "node:assert/strict";
import { existsSync, mkdtempSync, readFileSync, readdirSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import {
  LIVE_CONTENT_FILENAME,
  MAX_SKILL_BYTES,
  renderSkillMd,
  sanitizeSkillName,
  SkillInjector,
} from "../src/skill-injector.js";

test("sanitizeSkillName accepts kebab-case", () => {
  assert.equal(sanitizeSkillName("lictor-persona"), "lictor-persona");
  assert.equal(sanitizeSkillName("Foo"), "foo");
  assert.equal(sanitizeSkillName("  abc  "), "abc");
});

test("sanitizeSkillName rejects invalid names", () => {
  assert.equal(sanitizeSkillName("../etc/passwd"), null);
  assert.equal(sanitizeSkillName("with space"), null);
  assert.equal(sanitizeSkillName("9starts-with-digit"), null);
  assert.equal(sanitizeSkillName(""), null);
  assert.equal(sanitizeSkillName("a".repeat(100)), null);
});

test("SkillInjector [claude-plugin-dir]: writes, lists, deletes, cleans up", () => {
  const home = mkdtempSync(join(tmpdir(), "lictor-test-"));
  const inj = new SkillInjector("session-x", "claude-plugin-dir", { homeRoot: home });
  assert.ok(existsSync(inj.skillsDir));
  assert.equal(inj.skillsDir, join(home, ".lictor", "sessions", "session-x", "plugin", "skills"));
  const manifest = JSON.parse(readFileSync(join(inj.pluginDir, ".claude-plugin", "plugin.json"), "utf8"));
  assert.equal(manifest.name, "lictor");

  inj.writeSkill("hello", renderSkillMd({ name: "hello", description: "greet", body: "hi" }));
  inj.writeSkill("world", renderSkillMd({ name: "world", description: "bye", body: "ok" }));
  assert.deepEqual(inj.list(), ["hello", "world"]);

  const file = readFileSync(join(inj.skillsDir, "hello", "SKILL.md"), "utf8");
  assert.match(file, /^---\nname: hello\ndescription: greet\n---\n/);

  assert.equal(inj.deleteSkill("hello"), true);
  assert.deepEqual(inj.list(), ["world"]);

  inj.cleanup();
  assert.equal(existsSync(inj.sessionDir), false);
  rmSync(home, { recursive: true, force: true });
});

test("SkillInjector: SKILL.md stays loadable while the content file follows rewrites", () => {
  const home = mkdtempSync(join(tmpdir(), "lictor-test-"));
  const inj = new SkillInjector("session-z", "claude-plugin-dir", { homeRoot: home });
  const dir = join(inj.skillsDir, "live");
  const contentPath = join(dir, LIVE_CONTENT_FILENAME);
  inj.writeSkill("live", renderSkillMd({ name: "live", description: "stable", body: "first" }));
  // claude はこのファイルを起動時にしか読まない。
  const loaded = readFileSync(join(dir, "SKILL.md"), "utf8");
  assert.match(loaded, /^---\nname: live\ndescription: stable\n---\n/);
  assert.ok(loaded.includes(contentPath.replace(/\\/g, "/")), "pointer names the content file");
  assert.doesNotMatch(loaded, /first/);
  inj.writeSkill("live", renderSkillMd({ name: "live", description: "stable", body: "second" }));
  assert.equal(readFileSync(join(dir, "SKILL.md"), "utf8"), loaded);
  assert.match(readFileSync(contentPath, "utf8"), /second/);
  inj.writeSkill("bare", "no frontmatter");
  assert.match(readFileSync(join(inj.skillsDir, "bare", "SKILL.md"), "utf8"),
    /description: Lictor session skill bare\n/);
  inj.cleanup();
  rmSync(home, { recursive: true, force: true });
});

test("SkillInjector rejects oversize content", () => {
  const home = mkdtempSync(join(tmpdir(), "lictor-test-"));
  const inj = new SkillInjector("session-y", "claude-plugin-dir", { homeRoot: home });
  const big = "a".repeat(MAX_SKILL_BYTES + 1);
  assert.throws(() => inj.writeSkill("big", big), /exceeds/);
  inj.cleanup();
  rmSync(home, { recursive: true, force: true });
});

test("SkillInjector throws when constructed with 'none' strategy", () => {
  assert.throws(() => new SkillInjector("x", "none"), /should not be constructed/);
});

test("renderSkillMd flattens multiline description", () => {
  const md = renderSkillMd({
    name: "x",
    description: "line1\nline2\r\nline3",
    body: "  body  \n",
  });
  assert.match(md, /^---\nname: x\ndescription: line1 line2 line3\n---\n/);
  assert.match(md, /\nbody\n$/);
});
