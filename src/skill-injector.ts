import { mkdirSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import type { SkillStrategy } from "./provider.js";
import { lictorSessionsRoot } from "./session-dir.js";

/** claude が skill 名の前に付ける plugin 名 (`lictor:<skill>`)。 */
const PLUGIN_NAME = "lictor";

/** skill の現在の内容を置くファイル名 (SKILL.md と同じフォルダ)。 */
export const LIVE_CONTENT_FILENAME = "current.md";

/** Per-skill content cap (32 KiB). Skills are loaded into every turn. */
export const MAX_SKILL_BYTES = 32 * 1024;

/** Validate / normalize a skill name. Returns null when invalid. */
export function sanitizeSkillName(name: string): string | null {
  const trimmed = name.trim().toLowerCase();
  // kebab-case, must start with a letter, max 64 chars.
  if (!/^[a-z][a-z0-9-]{0,63}$/.test(trimmed)) return null;
  return trimmed;
}

export interface SkillInjectorOptions {
  /** Override the home dir (tests). */
  homeRoot?: string;
}

/**
 * Writes session-scoped skills as a Claude plugin that wrap.ts passes with
 * `--plugin-dir`:
 *
 *   `<homeRoot>/.lictor/sessions/<sessionId>/plugin/skills/<name>/`
 *     - `SKILL.md`   : name / description と、 現在の内容を読み直す指示
 *     - `current.md` : 現在の内容
 *
 * claude は plugin の SKILL.md 本文を起動時に読んで保持するため、 途中で書き換える
 * 内容は `current.md` に置く。
 *
 * `none` strategy: instantiation throws — caller should branch on
 * `provider.supportsSkills` before constructing.
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */
export class SkillInjector {
  readonly sessionDir: string;
  /** `--plugin-dir` に渡すフォルダ。 */
  readonly pluginDir: string;
  readonly skillsDir: string;
  readonly strategy: SkillStrategy;
  constructor(sessionId: string, strategy: SkillStrategy = "claude-plugin-dir", opts: SkillInjectorOptions = {}) {
    if (strategy === "none") {
      throw new Error("SkillInjector should not be constructed when provider.supportsSkills is false");
    }
    this.strategy = strategy;
    this.sessionDir = join(lictorSessionsRoot(opts.homeRoot ?? homedir()), sessionId);
    this.pluginDir = join(this.sessionDir, "plugin");
    this.skillsDir = join(this.pluginDir, "skills");
    mkdirSync(this.skillsDir, { recursive: true });
    const manifestDir = join(this.pluginDir, ".claude-plugin");
    mkdirSync(manifestDir, { recursive: true });
    writeFileSync(
      join(manifestDir, "plugin.json"),
      JSON.stringify({ name: PLUGIN_NAME, description: "Lictor session-scoped skills" }, null, 2),
      "utf8",
    );
  }

  writeSkill(rawName: string, content: string): void {
    const name = sanitizeSkillName(rawName);
    if (!name) throw new Error(`invalid skill name: ${JSON.stringify(rawName)}`);
    if (Buffer.byteLength(content, "utf8") > MAX_SKILL_BYTES) {
      throw new Error(`skill ${name}: content exceeds ${MAX_SKILL_BYTES} bytes`);
    }
    const dir = join(this.skillsDir, name);
    mkdirSync(dir, { recursive: true });
    const contentPath = join(dir, LIVE_CONTENT_FILENAME);
    // 本体を先に書き、 SKILL.md が存在しないファイルを指す瞬間を作らない。
    writeFileSync(contentPath, content, "utf8");
    writeFileSync(join(dir, "SKILL.md"), renderSkillPointer(name, content, contentPath), "utf8");
  }

  deleteSkill(rawName: string): boolean {
    const name = sanitizeSkillName(rawName);
    if (!name) return false;
    const dir = join(this.skillsDir, name);
    try {
      rmSync(dir, { recursive: true, force: true });
      return true;
    } catch {
      return false;
    }
  }

  /** Logical skill names this session has written (prefix stripped for codex). */
  list(): string[] {
    try {
      return readdirSync(this.skillsDir, { withFileTypes: true })
        .filter((d) => d.isDirectory())
        .map((d) => d.name)
        .sort();
    } catch {
      return [];
    }
  }

  cleanup(): void {
    try {
      rmSync(this.sessionDir, { recursive: true, force: true });
    } catch {
      // best-effort
    }
  }
}

/**
 * Wrap markdown content with the SKILL.md frontmatter Claude Code expects.
 * `description` is what the skill picker / hint UI shows; keep it short.
 */
export function renderSkillMd(opts: {
  name: string;
  description: string;
  body: string;
}): string {
  const safeDesc = opts.description.replace(/\r?\n/g, " ").trim();
  return `---\nname: ${opts.name}\ndescription: ${safeDesc}\n---\n\n${opts.body.trim()}\n`;
}

/** 本文の frontmatter にある 1 行の description。 無ければ null。 */
function frontmatterDescription(content: string): string | null {
  const frontmatter = /^---\r?\n([\s\S]*?)\r?\n---(?:\r?\n|$)/.exec(content)?.[1];
  return /^description:[ \t]*(\S.*?)[ \t]*$/m.exec(frontmatter ?? "")?.[1] ?? null;
}

/** claude が起動時に読む SKILL.md。 内容は呼ばれるたびに読み直させる。 */
function renderSkillPointer(name: string, content: string, contentPath: string): string {
  return renderSkillMd({
    name,
    description: frontmatterDescription(content) ?? `Lictor session skill ${name}`,
    body: [
      "このスキルの現在の内容は次のファイルにある。呼ばれるたびに Read で読み直し、その内容に従う。",
      "",
      contentPath.replace(/\\/g, "/"),
      "",
      "ファイルが無ければ、このスキルには今は内容が無い。",
    ].join("\n"),
  });
}
