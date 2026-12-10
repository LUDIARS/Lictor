/**
 * attach 起動時に Concordia へ載せる model / effort の決定.
 *
 * Remote Control が起こした claude は `--model <id>` 付きで起動され、 effort は
 * `--effort` か env `CLAUDE_EFFORT` で決まる。 pty ラップでは起動引数から取っていた
 * (provider-runtime-metadata.ts) が、 attach は claude を自分で起動しないので、
 * 次の順で決める。 値は正規化せず、 形だけ確かめる (provider CLI が正本)。
 *
 * - model : SessionStart の hook 入力 `model` > claude 本体の起動コマンドの `--model`
 * - effort: claude 本体の起動コマンドの `--effort` > env `CLAUDE_EFFORT`
 *
 * 起動コマンドは読むだけ。 claude 本体には何も送らない。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { providerRuntimeMetadata, type ProviderRuntimeMetadata } from "../provider-runtime-metadata.js";

/** runtime-model-effort.md の model と同じ形 (context-window 接尾辞 `[1m]` 等も許す)。 */
const MODEL_RE = /^[A-Za-z0-9][A-Za-z0-9._:[\]-]{0,99}$/;
const CLAUDE_EFFORTS = new Set(["low", "medium", "high", "xhigh", "max"]);
const COMMAND_LINE_TIMEOUT_MS = 5_000;

export function validModel(value: unknown): string | null {
  return typeof value === "string" && MODEL_RE.test(value.trim()) ? value.trim() : null;
}

export function validEffort(value: unknown): string | null {
  return typeof value === "string" && CLAUDE_EFFORTS.has(value.trim()) ? value.trim() : null;
}

/** Windows のコマンドライン文字列を引数へ分ける (二重引用符と `\"` だけを扱う)。 */
export function splitCommandLine(line: string): string[] {
  const args: string[] = [];
  let current = "";
  let quoted = false;
  let started = false;
  for (let i = 0; i < line.length; i += 1) {
    const ch = line[i];
    if (ch === "\\" && line[i + 1] === "\"") {
      current += "\"";
      started = true;
      i += 1;
    } else if (ch === "\"") {
      quoted = !quoted;
      started = true;
    } else if (!quoted && /\s/.test(ch)) {
      if (started) args.push(current);
      current = "";
      started = false;
    } else {
      current += ch;
      started = true;
    }
  }
  if (started) args.push(current);
  return args;
}

/** pid の起動コマンドを引数の並びで返す。 読めなければ null。 */
export function readProcessArgs(pid: number, platform: NodeJS.Platform = process.platform): string[] | null {
  try {
    if (platform === "win32") {
      const line = execFileSync("powershell.exe", [
        "-NoProfile", "-NonInteractive", "-Command",
        `(Get-CimInstance Win32_Process -Filter "ProcessId=${pid}").CommandLine`,
      ], { encoding: "utf8", timeout: COMMAND_LINE_TIMEOUT_MS, windowsHide: true, stdio: ["ignore", "pipe", "ignore"] });
      return line.trim() ? splitCommandLine(line.trim()) : null;
    }
    if (platform === "linux") {
      const raw = readFileSync(`/proc/${pid}/cmdline`, "utf8");
      return raw ? raw.split("\0").filter((arg) => arg !== "") : null;
    }
    const line = execFileSync("ps", ["-o", "args=", "-p", String(pid)], {
      encoding: "utf8", timeout: COMMAND_LINE_TIMEOUT_MS, stdio: ["ignore", "pipe", "ignore"],
    });
    return line.trim() ? splitCommandLine(line.trim()) : null;
  } catch {
    return null;
  }
}

export interface AttachRuntimeInput {
  claudePid: number;
  /** SessionStart の hook 入力にあった model (attach 引数 `--model` で渡る)。 */
  hookModel: string | null;
  env: NodeJS.ProcessEnv;
  readArgs?: (pid: number) => string[] | null;
}

export function resolveAttachRuntime(input: AttachRuntimeInput): ProviderRuntimeMetadata {
  const args = (input.readArgs ?? readProcessArgs)(input.claudePid) ?? [];
  // 先頭は実行ファイル。 provider 引数として解釈するのは 2 番目以降。
  const fromArgs = providerRuntimeMetadata("claude", args.slice(1));
  const model = validModel(input.hookModel) ?? validModel(fromArgs.model);
  const effort = validEffort(fromArgs.effort) ?? validEffort(input.env.CLAUDE_EFFORT);
  return {
    ...(model ? { model } : {}),
    ...(effort ? { effort } : {}),
  };
}
