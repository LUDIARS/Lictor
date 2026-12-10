/**
 * 自分の sidecar ポートの解決.
 *
 * 1. `LICTOR_PORT` (pty ラップが子へ渡す。 最優先)
 * 2. bridge attach の登録ファイル (claude session id から引く)
 *
 * claude session id は tool 子プロセスなら env の `CLAUDE_CODE_SESSION_ID`、
 * hook なら hook 入力の `session_id` を使う。 他セッションの id を推測しない。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { readLiveAttachRecord, resolveAttachDir } from "./attach-registry.js";

export interface SidecarPortInput {
  env: NodeJS.ProcessEnv;
  cwd: string;
  /** hook 入力の session_id。 無ければ env の CLAUDE_CODE_SESSION_ID を使う。 */
  claudeSessionId?: string | null;
  /** ユーザーのホーム (テスト用に差し替え可)。 */
  home?: string;
}

export function resolveSidecarPort(input: SidecarPortInput): string | null {
  const direct = input.env.LICTOR_PORT?.trim();
  if (direct) return direct;
  const sid = input.claudeSessionId?.trim() || input.env.CLAUDE_CODE_SESSION_ID?.trim();
  if (!sid) return null;
  const dir = resolveAttachDir({ env: input.env, cwd: input.cwd, home: input.home });
  if (!dir) return null;
  const record = readLiveAttachRecord(dir, sid);
  return record ? String(record.port) : null;
}
