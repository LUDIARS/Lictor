/**
 * Lictor のセッション用フォルダの置き場所.
 *
 * Ars ワークスペース直下の `<workspace>/.lictor/sessions` に置く。 ユーザーフォルダ
 * (homedir 配下) には作らない。 ワークスペースが決まらないときは代わりの場所を作らず、
 * 呼び出し側がセッション用フォルダ無しで起動する。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { mkdirSync, readFileSync, realpathSync, statSync, writeFileSync } from "node:fs";
import { dirname, isAbsolute, join, relative, resolve, sep } from "node:path";
import { resolveHarnessGuard } from "./harness-hook.js";

/** ワークスペースルートを指す env。 上から順に、 最初に値があるものを使う。 */
export const WORKSPACE_ROOT_ENV_KEYS = [
  "LUDIARS_ROOT",
  "CONCORDIA_WORKSPACE_ROOT",
  "EXCUBITOR_ARS_ROOT",
  "ARS_ROOT",
] as const;

export type SessionRootUnavailableReason =
  | "workspace-root-unresolved"
  | "workspace-root-not-absolute"
  | "workspace-root-missing"
  | "workspace-root-in-user-home";

export type SessionRootResolution =
  | { ok: true; workspaceRoot: string; sessionsRoot: string }
  | { ok: false; reason: SessionRootUnavailableReason };

export interface ResolveSessionRootInput {
  env: NodeJS.ProcessEnv;
  cwd: string;
  /** ユーザーのホームディレクトリ。 この配下は使わない。 */
  home: string;
}

/** env が無い起動では、 harness-guard を持つ cwd の祖先をワークスペースとみなす。 */
function workspaceRootFromCwd(cwd: string): string | null {
  const guard = resolveHarnessGuard(cwd);
  // `<root>/.claude/hooks/harness-guard.mjs`
  return guard ? dirname(dirname(dirname(guard))) : null;
}

function realPath(path: string): string {
  try {
    return realpathSync(path);
  } catch {
    return resolve(path);
  }
}

export function isInsideDirectory(path: string, parent: string): boolean {
  const rel = relative(parent, path);
  return rel === "" || (!isAbsolute(rel) && rel !== ".." && !rel.startsWith(`..${sep}`));
}

export function resolveSessionRoot(input: ResolveSessionRootInput): SessionRootResolution {
  const configured = WORKSPACE_ROOT_ENV_KEYS
    .map((key) => input.env[key]?.trim())
    .find((value) => value);
  const candidate = configured ?? workspaceRootFromCwd(input.cwd);
  if (!candidate) return { ok: false, reason: "workspace-root-unresolved" };
  if (!isAbsolute(candidate)) return { ok: false, reason: "workspace-root-not-absolute" };
  const workspaceRoot = resolve(candidate);
  if (!statSync(workspaceRoot, { throwIfNoEntry: false })?.isDirectory()) {
    return { ok: false, reason: "workspace-root-missing" };
  }
  // link 経由でホーム配下を指す場合も拒否する。
  if (isInsideDirectory(workspaceRoot, resolve(input.home))
    || isInsideDirectory(realPath(workspaceRoot), realPath(input.home))) {
    return { ok: false, reason: "workspace-root-in-user-home" };
  }
  return { ok: true, workspaceRoot, sessionsRoot: join(workspaceRoot, ".lictor", "sessions") };
}

/**
 * sessions 直下を作り、 `.lictor` 全体をワークスペースの git 追跡から外す
 * (ワークスペース側の `.gitignore` は変えない)。
 */
export function prepareSessionsRoot(sessionsRoot: string): void {
  mkdirSync(sessionsRoot, { recursive: true });
  const ignorePath = join(dirname(sessionsRoot), ".gitignore");
  let current = "";
  try {
    current = readFileSync(ignorePath, "utf8");
  } catch {
    // 無ければ書く。
  }
  if (!current.split(/\r?\n/).includes("*")) writeFileSync(ignorePath, "*\n", "utf8");
}
