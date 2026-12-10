/**
 * `lictor cli attach-hook` — SessionStart hook.
 *
 * Remote Control (bridge) が起こしたローカルセッションに、 headless の Lictor
 * (`lictor attach`) を後付けで起こす。 対象外 (pty ラップ済み・bridge 以外) なら何もしない。
 *
 * SessionStart hook はセッション起動を止めてはならないので、 全エラーを飲み込み常に
 * exit 0 で抜ける。 出力は additionalContext (attach できたことと使い方) だけ。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { spawn } from "node:child_process";
import { appendFileSync, closeSync, openSync, readFileSync } from "node:fs";
import { resolveLictorBin } from "../lictor-command.js";
import { buildAttachArgs } from "./attach-args.js";
import { mailboxPaths } from "./attach-mailbox.js";
import { decideAttach, type AttachHookInput, type AttachTarget } from "./attach-policy.js";
import {
  attachLogPath,
  prepareAttachDir,
  readLiveAttachRecord,
  resolveAttachDir,
  type AttachRecord,
} from "./attach-registry.js";

/** attach プロセスが登録ファイルを書くまで待つ上限。 */
const ATTACH_READY_TIMEOUT_MS = 10_000;
const ATTACH_READY_POLL_MS = 200;

export function renderAttachedContext(record: AttachRecord, inboxDir: string | null): string {
  const lines = [
    "[lictor/attach] このセッションは Remote Control 経由で起動されたため、 headless の Lictor を後付けしました。",
    `- sidecar: http://127.0.0.1:${record.port} (LICTOR_PORT 相当)`,
    `- model / effort: Concordia の登録に起動時の値を載せた (変更は claude 側で行う。 Lictor は打鍵しないので切り替えない)`,
    record.concordia_session_id
      ? "- Concordia 連携: 有効 (claim / task 登録 / chat / local PR 提出は通常どおり `lictor cli ...` で行う)"
      : "- Concordia 連携: 登録に失敗 (Concordia 不通)。 sidecar の Concordia 系操作は 503 になる",
    "- `lictor cli` は LICTOR_PORT が無くても、 このセッションの CLAUDE_CODE_SESSION_ID から sidecar を引く。",
    "- Lictor とのやりとりはファイルで行う (pty への打鍵・コンソール操作はしない)。",
    inboxDir
      ? `- Concordia からの指示・通知は ${inboxDir.replace(/\\/g, "/")} に 1 件 1 ファイル (JSON) で置かれ、 ツール実行後・発言時・ターン終了時に hook が渡す。 hook が無い場合はこのフォルダを直接読む。`
      : "- Concordia からの指示・通知は郵便受けのフォルダに置かれ、 ツール実行後・発言時・ターン終了時に hook が渡す。",
    "- 端末が無いため、 タイトル・rename・slash・keys など打鍵系の操作は使えない。",
  ];
  return lines.join("\n");
}

function sleep(ms: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

/** detached で `lictor attach` を起こす。 stdout は捨て、 stderr だけを log に残す。 */
function spawnAttach(target: AttachTarget, logPath: string | null): boolean {
  const bin = resolveLictorBin();
  if (!bin) return false;
  const logFd = logPath ? openSync(logPath, "a") : null;
  try {
    const child = spawn(process.execPath, [bin, ...buildAttachArgs(target)], {
      cwd: target.cwd,
      detached: true,
      stdio: ["ignore", "ignore", logFd ?? "ignore"],
      windowsHide: true,
      env: process.env,
    });
    child.unref();
    return true;
  } finally {
    if (logFd !== null) closeSync(logFd);
  }
}

async function waitForRecord(dir: string, claudeSessionId: string): Promise<AttachRecord | null> {
  const deadline = Date.now() + ATTACH_READY_TIMEOUT_MS;
  while (Date.now() < deadline) {
    const record = readLiveAttachRecord(dir, claudeSessionId);
    if (record) return record;
    await sleep(ATTACH_READY_POLL_MS);
  }
  return null;
}

/** Bash ツールにも LICTOR_PORT を見せる (CLAUDE_ENV_FILE は SessionStart だけが書ける)。 */
function exportPortToEnvFile(env: NodeJS.ProcessEnv, record: AttachRecord): void {
  const envFile = env.CLAUDE_ENV_FILE?.trim();
  if (!envFile) return;
  try {
    appendFileSync(envFile, `export LICTOR_PORT=${record.port}\n`, "utf8");
  } catch {
    // best-effort: lictor cli は登録ファイルから解決できる。
  }
}

export async function handleAttachHook(raw: string, env: NodeJS.ProcessEnv, cwd: string): Promise<string | null> {
  const input = JSON.parse(raw) as AttachHookInput;
  const decision = decideAttach(env, input, cwd);
  if (!decision.attach) return null;
  const target = decision.target;
  const dir = resolveAttachDir({ env, cwd: target.cwd });
  if (!dir) return null;
  prepareAttachDir(dir);
  let record = readLiveAttachRecord(dir, target.claudeSessionId);
  if (!record) {
    if (!spawnAttach(target, attachLogPath(dir, target.claudeSessionId))) return null;
    record = await waitForRecord(dir, target.claudeSessionId);
  }
  if (!record) return null;
  exportPortToEnvFile(env, record);
  return JSON.stringify({
    hookSpecificOutput: {
      hookEventName: "SessionStart",
      additionalContext: renderAttachedContext(record, mailboxPaths(dir, target.claudeSessionId)?.inbox ?? null),
    },
  });
}

export async function runAttachHook(): Promise<void> {
  try {
    const out = await handleAttachHook(readFileSync(0, "utf8"), process.env, process.cwd());
    if (out) process.stdout.write(`${out}\n`);
  } catch (error) {
    process.stderr.write(`lictor attach-hook: ${(error as Error).message}\n`);
  }
  process.exit(0);
}
