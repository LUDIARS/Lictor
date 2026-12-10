/**
 * `lictor cli wt ...` の引数を sidecar `POST /v1/worktree` の body へ変換する (純関数)。
 * 相対パスは呼び出し元の cwd から絶対パスにする。 値の検証は sidecar 側
 * (`parseWorktreeRequest`) が行う。
 *
 * @implements spec/feature/structor-worktree.md
 */
import { resolve } from "node:path";
import type { WorktreeRequest } from "./worktree-request.js";

export function buildWorktreeCliRequest(args: readonly string[], cwd: string): WorktreeRequest | null {
  const [op, ...rest] = args;
  const abs = (p: string) => resolve(cwd, p);
  switch (op) {
    case "add":
      return rest.length === 3 ? { op, repo: abs(rest[0]), path: abs(rest[1]), branch: rest[2] } : null;
    case "remove":
      return rest.length === 1 ? { op, path: abs(rest[0]) } : null;
    case "prune":
      return rest.length === 1 ? { op, repo: abs(rest[0]) } : null;
    case "link-deps":
      return rest.length === 1 ? { op, worktree: abs(rest[0]) } : null;
    case "branch-remove":
      return rest.length === 2 ? { op, repo: abs(rest[0]), branch: rest[1] } : null;
    default:
      return null;
  }
}
