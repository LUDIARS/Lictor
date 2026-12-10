/**
 * sidecar `POST /v1/worktree` の要求を検証し、 Structor の引数へ組み立てる (純関数)。
 *
 * worktree の作成・片付けの可否 (取り込み済みか・使用中か・未コミットが無いか) は
 * Structor が自分で確かめて理由付きで断る。 ここでは引数の形だけを確かめ、
 * Structor のフラグとして読まれる値 (先頭の `-`) と制御文字を通さない。
 *
 * @implements spec/feature/structor-worktree.md
 */
import { isAbsolute as isAbsolutePosix } from "node:path/posix";
import { isAbsolute as isAbsoluteWin32 } from "node:path/win32";

export type WorktreeRequest =
  | { op: "add"; repo: string; path: string; branch: string }
  | { op: "remove"; path: string }
  | { op: "prune"; repo: string }
  | { op: "link-deps"; worktree: string }
  | { op: "branch-remove"; repo: string; branch: string };

export type WorktreeOpName = WorktreeRequest["op"];

export type ParseResult = { ok: true; value: WorktreeRequest } | { ok: false; error: string };

export const PATH_MAX_CHARS = 1024;
const BRANCH_RE = /^[A-Za-z0-9][A-Za-z0-9._/-]{0,199}$/;
// eslint-disable-next-line no-control-regex
const CONTROL_RE = /[\u0000-\u001f\u007f]/;

/** op ごとに受け取るキー (op を除く)。 これ以外のキーは断る。 */
const KEYS: Record<WorktreeOpName, readonly string[]> = {
  add: ["repo", "path", "branch"],
  remove: ["path"],
  prune: ["repo"],
  "link-deps": ["worktree"],
  "branch-remove": ["repo", "branch"],
};

export function isWorktreeOpName(value: unknown): value is WorktreeOpName {
  return typeof value === "string" && Object.prototype.hasOwnProperty.call(KEYS, value);
}

function validPath(value: unknown): value is string {
  return typeof value === "string"
    && value.length > 0
    && value.length <= PATH_MAX_CHARS
    && value === value.trim()
    && !value.startsWith("-")
    && !CONTROL_RE.test(value)
    && (isAbsoluteWin32(value) || isAbsolutePosix(value));
}

function validBranch(value: unknown): value is string {
  return typeof value === "string"
    && BRANCH_RE.test(value)
    && !value.includes("..")
    && !value.includes("//")
    && !value.endsWith("/")
    && !value.endsWith(".")
    && !value.endsWith(".lock");
}

export function parseWorktreeRequest(body: unknown): ParseResult {
  if (!body || typeof body !== "object" || Array.isArray(body)) return { ok: false, error: "invalid_body" };
  const input = body as Record<string, unknown>;
  if (!isWorktreeOpName(input.op)) return { ok: false, error: "unknown_op" };
  const op = input.op;
  const allowed = KEYS[op];
  if (Object.keys(input).some((key) => key !== "op" && !allowed.includes(key))) {
    return { ok: false, error: "unexpected_field" };
  }
  for (const key of allowed) {
    const value = input[key];
    const valid = key === "branch" ? validBranch(value) : validPath(value);
    if (!valid) return { ok: false, error: key === "branch" ? "invalid_branch" : `invalid_${key}` };
  }
  const v = input as Record<string, string>;
  switch (op) {
    case "add": return { ok: true, value: { op, repo: v.repo, path: v.path, branch: v.branch } };
    case "remove": return { ok: true, value: { op, path: v.path } };
    case "prune": return { ok: true, value: { op, repo: v.repo } };
    case "link-deps": return { ok: true, value: { op, worktree: v.worktree } };
    case "branch-remove": return { ok: true, value: { op, repo: v.repo, branch: v.branch } };
  }
}

/** Structor へ渡す引数 (`--json` 付き)。 shell を通さず execFile に渡す。 */
export function structorArgs(request: WorktreeRequest): string[] {
  switch (request.op) {
    case "add": return ["--json", "worktree", "add", request.repo, request.path, request.branch];
    case "remove": return ["--json", "worktree", "remove", request.path];
    case "prune": return ["--json", "worktree", "prune", request.repo];
    case "link-deps": return ["--json", "link-deps", request.worktree];
    case "branch-remove": return ["--json", "branch", "remove", request.repo, request.branch];
  }
}
