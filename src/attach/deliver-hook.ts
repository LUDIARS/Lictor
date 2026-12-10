/**
 * `lictor cli attach-deliver <Event>` — 受信箱を取り出してモデルへ渡す hook.
 *
 * PostToolUse / UserPromptSubmit / Stop に登録する。 attach していないセッション
 * (sidecar が解決できない・pty ラップ済みで受信箱が無い) では何も出力しない。
 * hook の失敗でターンを止めないよう、 全エラーを飲み込み常に exit 0。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import http from "node:http";
import { readFileSync } from "node:fs";
import { ATTACH_INBOX_DRAIN_PATH, buildDeliveryOutput, isDeliveryEvent } from "./attach-delivery.js";
import type { InboxDrain } from "./attach-inbox.js";
import { resolveSidecarPort } from "./attach-port.js";

const DRAIN_TIMEOUT_MS = 3_000;

interface DeliverHookInput {
  session_id?: unknown;
  cwd?: unknown;
}

function isDrain(value: unknown): value is InboxDrain {
  return !!value && typeof value === "object"
    && Array.isArray((value as InboxDrain).items)
    && Number.isSafeInteger((value as InboxDrain).dropped);
}

function drainInbox(port: string): Promise<InboxDrain | null> {
  return new Promise((resolve) => {
    const req = http.request({
      host: "127.0.0.1", port: Number(port), method: "POST", path: ATTACH_INBOX_DRAIN_PATH,
      timeout: DRAIN_TIMEOUT_MS,
    }, (res) => {
      const chunks: Buffer[] = [];
      res.on("data", (chunk: Buffer) => chunks.push(chunk));
      res.on("end", () => {
        if (res.statusCode !== 200) return resolve(null);
        try {
          const parsed: unknown = JSON.parse(Buffer.concat(chunks).toString("utf8"));
          resolve(isDrain(parsed) ? parsed : null);
        } catch {
          resolve(null);
        }
      });
    });
    req.on("timeout", () => req.destroy());
    req.on("error", () => resolve(null));
    req.end();
  });
}

export async function handleDeliverHook(
  event: string,
  raw: string,
  env: NodeJS.ProcessEnv,
  cwd: string,
): Promise<string | null> {
  if (!isDeliveryEvent(event)) return null;
  // pty ラップ配下 (LICTOR_PID がある) は inject を打鍵で受け取るので受信箱を持たない。
  if (env.LICTOR_PID?.trim()) return null;
  let input: DeliverHookInput = {};
  try {
    input = JSON.parse(raw) as DeliverHookInput;
  } catch {
    // 入力が無くても env の session id で解決できる。
  }
  const port = resolveSidecarPort({
    env,
    cwd: typeof input.cwd === "string" && input.cwd ? input.cwd : cwd,
    claudeSessionId: typeof input.session_id === "string" ? input.session_id : null,
  });
  if (!port) return null;
  const drain = await drainInbox(port);
  if (!drain) return null;
  const output = buildDeliveryOutput(event, drain);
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
    const out = await handleDeliverHook(args[0] ?? "", raw, process.env, process.cwd());
    if (out) process.stdout.write(`${out}\n`);
  } catch (error) {
    process.stderr.write(`lictor attach-deliver: ${(error as Error).message}\n`);
  }
  process.exit(0);
}
