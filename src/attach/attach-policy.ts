/**
 * bridge attach を起こすかどうかの判定 (純粋関数)。
 *
 * Remote Control (`claude rc`) が起こしたローカルセッションは `claude --print
 * --sdk-url ...` として headless で動き、 `lictor claude` の pty ラップを通らない。
 * そのため LICTOR_PORT が無く、 Concordia 連携 (claim / task / chat / inject /
 * local PR) が一切効かない。 SessionStart hook でこの判定を通ったときだけ、 headless の
 * Lictor を後付けで起こす。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

/** attach 対象とする `CLAUDE_CODE_ENVIRONMENT_KIND` の既定値。 */
export const DEFAULT_ATTACH_KINDS = ["bridge"] as const;

/** Claude session id として受け付ける形 (ファイル名にも使うので厳しめ)。 */
const SESSION_ID_RE = /^[A-Za-z0-9][A-Za-z0-9_-]{0,127}$/;

export interface AttachHookInput {
  session_id?: unknown;
  transcript_path?: unknown;
  cwd?: unknown;
  source?: unknown;
  /** Claude Code が SessionStart の入力に載せる model (版によっては無い)。 */
  model?: unknown;
}

export type AttachSkipReason =
  | "already-wrapped"
  | "disabled"
  | "concordia-disabled"
  | "not-target-kind"
  | "no-session-id"
  | "no-claude-pid";

export interface AttachTarget {
  claudeSessionId: string;
  claudePid: number;
  cwd: string;
  transcriptPath: string | null;
  environmentKind: string | null;
  /** hook 入力の model。 無ければ null (attach 側が起動コマンドから補う)。 */
  model: string | null;
}

export type AttachDecision =
  | { attach: true; target: AttachTarget }
  | { attach: false; reason: AttachSkipReason };

export function isValidClaudeSessionId(value: unknown): value is string {
  return typeof value === "string" && SESSION_ID_RE.test(value);
}

/** `LICTOR_ATTACH_KINDS` (カンマ区切り) があればそれ、 無ければ既定。 */
export function attachKinds(env: NodeJS.ProcessEnv): string[] {
  const raw = env.LICTOR_ATTACH_KINDS?.trim();
  if (!raw) return [...DEFAULT_ATTACH_KINDS];
  return raw.split(",").map((kind) => kind.trim()).filter(Boolean);
}

function parsePid(raw: string | undefined): number | null {
  if (!raw || !/^\d+$/.test(raw.trim())) return null;
  const pid = Number(raw.trim());
  return Number.isSafeInteger(pid) && pid > 0 ? pid : null;
}

export function decideAttach(
  env: NodeJS.ProcessEnv,
  input: AttachHookInput,
  fallbackCwd: string,
): AttachDecision {
  // `lictor claude` 配下は既に sidecar を持つ。 二重に起こさない。
  if (env.LICTOR_PORT?.trim()) return { attach: false, reason: "already-wrapped" };
  if (env.LICTOR_ATTACH === "0") return { attach: false, reason: "disabled" };
  if (env.LICTOR_DISABLE_CONCORDIA === "1") return { attach: false, reason: "concordia-disabled" };
  const kind = env.CLAUDE_CODE_ENVIRONMENT_KIND?.trim() || null;
  // LICTOR_ATTACH=1 は種別を問わず明示的に attach させる (手元での検証用)。
  if (env.LICTOR_ATTACH !== "1" && (!kind || !attachKinds(env).includes(kind))) {
    return { attach: false, reason: "not-target-kind" };
  }
  if (!isValidClaudeSessionId(input.session_id)) return { attach: false, reason: "no-session-id" };
  // attach の寿命は claude 本体に結び付ける。 pid が分からなければ起こさない
  // (孤児になった Lictor が Concordia に生き残るのを避ける)。
  const claudePid = parsePid(env.CLAUDE_PID);
  if (claudePid === null) return { attach: false, reason: "no-claude-pid" };
  return {
    attach: true,
    target: {
      claudeSessionId: input.session_id,
      claudePid,
      cwd: typeof input.cwd === "string" && input.cwd.trim() ? input.cwd : fallbackCwd,
      transcriptPath: typeof input.transcript_path === "string" && input.transcript_path.trim()
        ? input.transcript_path
        : null,
      environmentKind: kind,
      model: typeof input.model === "string" && input.model.trim() ? input.model.trim() : null,
    },
  };
}
