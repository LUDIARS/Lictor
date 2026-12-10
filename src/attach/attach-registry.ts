/**
 * bridge attach の登録ファイル (`<workspace>/.lictor/attached/<claude-session-id>.json`).
 *
 * attach したセッションの tool 子プロセスには後から LICTOR_PORT を足せない。 そこで
 * `lictor cli` と hook は env の `CLAUDE_CODE_SESSION_ID` (または hook 入力の session_id)
 * からこのファイルを引き、 自分の sidecar ポートを解決する。 ファイルは attach プロセスが
 * 書き、 終了時に自分のものだけ消す。 プロセスが死んでいる記録は無効として扱う。
 *
 * ユーザーフォルダには置かない (session-dir.ts と同じワークスペース解決を使う)。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import { prepareSessionsRoot, resolveSessionRoot } from "../session-dir.js";
import { isValidClaudeSessionId } from "./attach-policy.js";

export interface AttachRecord {
  claude_session_id: string;
  claude_pid: number;
  lictor_pid: number;
  port: number;
  concordia_session_id: string | null;
  cwd: string;
  started_at: string;
}

export interface AttachDirInput {
  env: NodeJS.ProcessEnv;
  cwd: string;
  home?: string;
}

/** 登録ファイルの置き場所。 ワークスペースが決まらなければ null。 */
export function resolveAttachDir(input: AttachDirInput): string | null {
  const resolved = resolveSessionRoot({ env: input.env, cwd: input.cwd, home: input.home ?? homedir() });
  return resolved.ok ? join(resolved.workspaceRoot, ".lictor", "attached") : null;
}

/** 置き場所を作り、 `.lictor` を git 追跡から外す。 */
export function prepareAttachDir(dir: string): void {
  prepareSessionsRoot(dir);
}

export function attachRecordPath(dir: string, claudeSessionId: string): string | null {
  return isValidClaudeSessionId(claudeSessionId) ? join(dir, `${claudeSessionId}.json`) : null;
}

export function attachLogPath(dir: string, claudeSessionId: string): string | null {
  return isValidClaudeSessionId(claudeSessionId) ? join(dir, `${claudeSessionId}.log`) : null;
}

function isRecord(value: unknown): value is AttachRecord {
  if (!value || typeof value !== "object") return false;
  const v = value as Record<string, unknown>;
  return typeof v.claude_session_id === "string"
    && Number.isSafeInteger(v.claude_pid)
    && Number.isSafeInteger(v.lictor_pid)
    && Number.isSafeInteger(v.port) && Number(v.port) > 0 && Number(v.port) < 65536
    && (v.concordia_session_id === null || typeof v.concordia_session_id === "string")
    && typeof v.cwd === "string"
    && typeof v.started_at === "string";
}

/** 途中まで書かれたファイルを読ませないよう、 一時ファイルから rename する。 */
export function writeAttachRecord(dir: string, record: AttachRecord): void {
  const path = attachRecordPath(dir, record.claude_session_id);
  if (!path) throw new Error("invalid claude session id");
  const tmp = `${path}.${process.pid}.tmp`;
  writeFileSync(tmp, JSON.stringify(record, null, 2), "utf8");
  renameSync(tmp, path);
}

export function readAttachRecord(dir: string, claudeSessionId: string): AttachRecord | null {
  const path = attachRecordPath(dir, claudeSessionId);
  if (!path) return null;
  try {
    const parsed: unknown = JSON.parse(readFileSync(path, "utf8"));
    return isRecord(parsed) && parsed.claude_session_id === claudeSessionId ? parsed : null;
  } catch {
    return null;
  }
}

/** 自分 (lictorPid) が書いた記録だけを消す。 後継の attach が書いた記録は残す。 */
export function removeAttachRecord(dir: string, claudeSessionId: string, lictorPid: number): void {
  const current = readAttachRecord(dir, claudeSessionId);
  if (!current || current.lictor_pid !== lictorPid) return;
  const path = attachRecordPath(dir, claudeSessionId);
  if (path) rmSync(path, { force: true });
}

/** `process.kill(pid, 0)` で生存確認する。 EPERM は「居るが触れない」 なので生存扱い。 */
export function isPidAlive(pid: number, kill: typeof process.kill = process.kill): boolean {
  if (!Number.isSafeInteger(pid) || pid <= 0) return false;
  try {
    kill(pid, 0);
    return true;
  } catch (error) {
    return (error as NodeJS.ErrnoException).code === "EPERM";
  }
}

/** attach プロセスが生きている記録だけを返す。 */
export function readLiveAttachRecord(
  dir: string,
  claudeSessionId: string,
  alive: (pid: number) => boolean = (pid) => isPidAlive(pid),
): AttachRecord | null {
  const record = readAttachRecord(dir, claudeSessionId);
  return record && alive(record.lictor_pid) ? record : null;
}
