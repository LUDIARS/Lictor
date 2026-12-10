/**
 * `lictor attach` の引数 (attach-hook が組み立てて渡す)。
 *
 *   lictor attach --claude-session-id <id> --claude-pid <pid> --cwd <path>
 *                 [--transcript <path>] [--kind <environment-kind>] [--model <id>]
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { isValidClaudeSessionId, type AttachTarget } from "./attach-policy.js";

const FLAGS = ["--claude-session-id", "--claude-pid", "--cwd", "--transcript", "--kind", "--model"] as const;

export function buildAttachArgs(target: AttachTarget): string[] {
  const args = [
    "attach",
    "--claude-session-id", target.claudeSessionId,
    "--claude-pid", String(target.claudePid),
    "--cwd", target.cwd,
  ];
  if (target.transcriptPath) args.push("--transcript", target.transcriptPath);
  if (target.environmentKind) args.push("--kind", target.environmentKind);
  if (target.model) args.push("--model", target.model);
  return args;
}

/** 不正な引数は Error (attach プロセスは起動しない)。 */
export function parseAttachArgs(argv: readonly string[]): AttachTarget {
  const values = new Map<string, string>();
  for (let i = 0; i < argv.length; i += 2) {
    const flag = argv[i];
    const value = argv[i + 1];
    if (!(FLAGS as readonly string[]).includes(flag) || value === undefined) {
      throw new Error(`invalid attach argument: ${flag ?? "(missing)"}`);
    }
    values.set(flag, value);
  }
  const sid = values.get("--claude-session-id");
  if (!isValidClaudeSessionId(sid)) throw new Error("--claude-session-id is required");
  const pidRaw = values.get("--claude-pid") ?? "";
  const pid = /^\d+$/.test(pidRaw) ? Number(pidRaw) : NaN;
  if (!Number.isSafeInteger(pid) || pid <= 0) throw new Error("--claude-pid is required");
  const cwd = values.get("--cwd");
  if (!cwd) throw new Error("--cwd is required");
  return {
    claudeSessionId: sid,
    claudePid: pid,
    cwd,
    transcriptPath: values.get("--transcript") ?? null,
    environmentKind: values.get("--kind") ?? null,
    model: values.get("--model") ?? null,
  };
}
