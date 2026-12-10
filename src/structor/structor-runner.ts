/**
 * Structor (LUDIARS の repo 整備 CLI) を shell を通さずに起動し、 結果を分類する。
 *
 * Structor は前提条件を自分で確かめ、 断るときは理由のコードを返し、 監査ログを残す。
 * Lictor は結果をそのまま返し、 断られた操作を別の手段でやり直さない。
 *
 * 終了コード: 0 完了 / 2 使い方 / 3 拒否 / 1 内部エラー (Structor README)。
 *
 * @implements spec/feature/structor-worktree.md
 */
import { execFile } from "node:child_process";
import { join } from "node:path";

export type StructorStatus = "done" | "refused" | "usage" | "error" | "unavailable";

export interface StructorOutcome {
  status: StructorStatus;
  exit_code: number | null;
  operation?: string;
  result?: unknown;
  error?: { code: string; message: string };
}

export interface ExecOutput {
  code: number | null;
  stdout: string;
  stderr: string;
  /** 起動自体の失敗 (ENOENT など)。 */
  spawnError?: string;
}

export type ExecFn = (file: string, args: string[], timeoutMs: number) => Promise<ExecOutput>;

/** worktree remove は node_modules などの削除を含むので長めに待つ。 */
export const STRUCTOR_TIMEOUT_MS = 180_000;
const OUTPUT_MAX_BYTES = 1_000_000;
const MESSAGE_MAX_CHARS = 2_000;

/** LICTOR_STRUCTOR_BIN > %LOCALAPPDATA%/Structor/bin/structor.exe。 Windows 以外で指定が無ければ null。 */
export function resolveStructorPath(env: NodeJS.ProcessEnv, platform: NodeJS.Platform = process.platform): string | null {
  const explicit = env.LICTOR_STRUCTOR_BIN?.trim();
  if (explicit) return explicit;
  if (platform !== "win32") return null;
  const localAppData = env.LOCALAPPDATA?.trim();
  return localAppData ? join(localAppData, "Structor", "bin", "structor.exe") : null;
}

export const execStructor: ExecFn = (file, args, timeoutMs) => new Promise((resolve) => {
  execFile(file, args, { timeout: timeoutMs, maxBuffer: OUTPUT_MAX_BYTES, windowsHide: true, encoding: "utf8" },
    (error, stdout, stderr) => {
      const err = error as (Omit<NodeJS.ErrnoException, "code"> & { code?: number | string; killed?: boolean }) | null;
      if (err?.killed) {
        resolve({ code: null, stdout: String(stdout ?? ""), stderr: String(stderr ?? ""), spawnError: "ETIMEDOUT" });
        return;
      }
      if (err && typeof err.code === "string") {
        resolve({ code: null, stdout: String(stdout ?? ""), stderr: String(stderr ?? ""), spawnError: err.code });
        return;
      }
      resolve({ code: err ? (typeof err.code === "number" ? err.code : null) : 0,
        stdout: String(stdout ?? ""), stderr: String(stderr ?? "") });
    });
});

function statusFor(code: number | null): StructorStatus {
  if (code === 0) return "done";
  if (code === 3) return "refused";
  if (code === 2) return "usage";
  return "error";
}

function clip(text: string): string {
  return text.length > MESSAGE_MAX_CHARS ? `${text.slice(0, MESSAGE_MAX_CHARS)}…` : text;
}

/** Structor の `--json` 出力 (1 行の JSON) と終了コードを結果へまとめる。 */
export function classifyStructorOutput(output: ExecOutput): StructorOutcome {
  if (output.spawnError) {
    // 時間切れは Structor が途中まで進めた可能性がある。 結果不明として返し、 呼び出し側は
    // 同じ操作を再送せず、 worktree / branch の状態を読んで確かめる。
    const code = output.spawnError === "ENOENT" ? "structor_not_found"
      : output.spawnError === "ETIMEDOUT" ? "structor_outcome_unknown" : "structor_spawn_failed";
    return { status: output.spawnError === "ENOENT" ? "unavailable" : "error", exit_code: null,
      error: { code, message: output.spawnError } };
  }
  const status = statusFor(output.code);
  let parsed: Record<string, unknown> | null = null;
  try {
    const value = JSON.parse(output.stdout.trim()) as unknown;
    if (value && typeof value === "object" && !Array.isArray(value)) parsed = value as Record<string, unknown>;
  } catch {
    parsed = null;
  }
  if (!parsed) {
    return { status: status === "done" ? "error" : status, exit_code: output.code,
      error: { code: "unreadable_output", message: clip(output.stderr.trim() || output.stdout.trim()) } };
  }
  const outcome: StructorOutcome = { status, exit_code: output.code };
  if (typeof parsed.operation === "string") outcome.operation = parsed.operation;
  if (parsed.result !== undefined) outcome.result = parsed.result;
  const error = parsed.error as { code?: unknown; message?: unknown } | undefined;
  if (error && typeof error === "object") {
    outcome.error = { code: typeof error.code === "string" ? error.code : "unknown",
      message: typeof error.message === "string" ? clip(error.message) : "" };
  }
  return outcome;
}

export async function runStructor(
  args: string[],
  options: { env: NodeJS.ProcessEnv; exec?: ExecFn; platform?: NodeJS.Platform; timeoutMs?: number },
): Promise<StructorOutcome> {
  const file = resolveStructorPath(options.env, options.platform);
  if (!file) {
    return { status: "unavailable", exit_code: null,
      error: { code: "structor_not_configured", message: "set LICTOR_STRUCTOR_BIN or install Structor" } };
  }
  const exec = options.exec ?? execStructor;
  return classifyStructorOutput(await exec(file, args, options.timeoutMs ?? STRUCTOR_TIMEOUT_MS));
}

/** sidecar の HTTP 応答コード。 断り (3) は 409、 使い方 (2) は 400、 Structor が無いときは 503。 */
export function httpStatusFor(outcome: StructorOutcome): number {
  switch (outcome.status) {
    case "done": return 200;
    case "refused": return 409;
    case "usage": return 400;
    case "unavailable": return 503;
    case "error": return 502;
  }
}
