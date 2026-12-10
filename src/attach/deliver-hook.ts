/**
 * `lictor cli attach-deliver <Event>` — 郵便受け (ファイル) の通知をモデルへ渡す hook.
 *
 * PostToolUse / UserPromptSubmit / Stop に登録する。 sidecar には問い合わせず、
 * `<attach-dir>/<claude-session-id>/inbox/` のファイルを `delivered/` へ移して読むだけ。
 * attach していないセッション・pty ラップ配下 (LICTOR_PID がある) では何も出力しない。
 * hook の失敗でターンを止めないよう、 全エラーを飲み込み常に exit 0。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { existsSync, readFileSync } from "node:fs";
import { buildDeliveryOutput, isDeliveryEvent } from "./attach-delivery.js";
import { mailboxPaths, takeMail } from "./attach-mailbox.js";
import { resolveAttachDir } from "./attach-registry.js";

interface DeliverHookInput {
  session_id?: unknown;
  cwd?: unknown;
}

export interface DeliverHookOptions {
  /** ユーザーのホーム (テスト用に差し替え可)。 */
  home?: string;
}

export function handleDeliverHook(
  event: string,
  raw: string,
  env: NodeJS.ProcessEnv,
  cwd: string,
  options: DeliverHookOptions = {},
): string | null {
  if (!isDeliveryEvent(event)) return null;
  // pty ラップ配下は Cc の inject を打鍵で受け取るので郵便受けを持たない。
  if (env.LICTOR_PID?.trim()) return null;
  let input: DeliverHookInput = {};
  try {
    input = JSON.parse(raw) as DeliverHookInput;
  } catch {
    // 入力が無くても env の session id で引ける。
  }
  const sid = (typeof input.session_id === "string" && input.session_id.trim())
    || env.CLAUDE_CODE_SESSION_ID?.trim();
  if (!sid) return null;
  const dir = resolveAttachDir({
    env,
    cwd: typeof input.cwd === "string" && input.cwd ? input.cwd : cwd,
    home: options.home,
  });
  if (!dir) return null;
  const paths = mailboxPaths(dir, sid);
  if (!paths || !existsSync(paths.inbox)) return null;
  const output = buildDeliveryOutput(event, takeMail(paths));
  return output ? JSON.stringify(output) : null;
}

export async function runDeliverHook(args: readonly string[]): Promise<void> {
  try {
    let raw = "";
    try {
      raw = readFileSync(0, "utf8");
    } catch {
      // stdin が無い起動でも続ける。
    }
    const out = handleDeliverHook(args[0] ?? "", raw, process.env, process.cwd());
    if (out) process.stdout.write(`${out}\n`);
  } catch (error) {
    process.stderr.write(`lictor attach-deliver: ${(error as Error).message}\n`);
  }
  process.exit(0);
}
