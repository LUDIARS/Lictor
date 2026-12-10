/**
 * 実行中セッションの定期的な状態反映 (stat / active-repo / branch / pending-tasks /
 * conflicts / 自動タイトル)。 pty ラップ (wrap.ts) と bridge attach (attach/run-attached.ts)
 * の両方から使う。 どの処理も best-effort で、 失敗しても呼び出し元を止めない。
 */

import type { SidecarContext } from "./sidecar.js";
import { applyTitleWithMarks, isNotifyStale } from "./event-reactor.js";
import { gatherRepoStat } from "./stat.js";
import { withRepoOrigin } from "./repo-origin.js";
import { renderSkillMd, type SkillInjector } from "./skill-injector.js";
import { findRepoMemories, memoryDirForCwd, renderMemoryDigest, repoLeafFromCwd } from "./memory-loader.js";
import { refreshConflictState } from "./conflict-watcher.js";
import { refreshPendingTasksSkill } from "./pending-tasks.js";
import { relayTask } from "./task-relay.js";
import { writeSessionStateSkill } from "./session-state-skill.js";
import {
  activeReposPath,
  pickActiveRepo,
  readActiveRepos,
  resolveActiveRepoRoots,
  resolveActiveReposDir,
} from "./active-repos.js";

export const STAT_INTERVAL_MS = 10 * 60 * 1000;
export const POLL_INTERVAL_MS = 60 * 1000;

export function applyAutoTitle(ctx: SidecarContext, stat: ReturnType<typeof gatherRepoStat>): void {
  // 状態由来のタイトル更新は完全に best-effort。 ここで throw すると status loop
  // だけでなく sidecar の refreshAutoTitle 等 非 status 呼び出し元にも波及するため、
  // never-throw を保証する (タイトルが古くなる < 主処理を止めない)。
  try {
    // Drop stale notify marks before composing so old "[!]" doesn't linger
    // past its TTL across stat refreshes.
    if (isNotifyStale(ctx.notifyState)) {
      ctx.notifyState.mark = null;
      ctx.notifyState.expiresAt = null;
    }
    applyTitleWithMarks(
      ctx.titleState,
      {
        persona: ctx.meta.persona,
        roleLabel: ctx.roleLabel,
        stat,
        cwd: ctx.meta.cwd,
      },
      {
        conflict: ctx.conflictState.titleMark,
        notify: ctx.notifyState.mark,
      },
    );
  } catch (err) {
    process.stderr.write(`lictor: applyAutoTitle best-effort failed: ${(err as Error).message}\n`);
  }
}

const SESSION_CONTEXT_SKILL_NAME = "lictor-session-context";

export function syncSessionContextSkill(injector: SkillInjector, cwd: string): void {
  try {
    const memDir = memoryDirForCwd(cwd);
    const repoLeaf = repoLeafFromCwd(cwd);
    const matches = findRepoMemories(memDir, repoLeaf, 3);
    if (matches.length === 0) {
      injector.deleteSkill(SESSION_CONTEXT_SKILL_NAME);
      return;
    }
    injector.writeSkill(
      SESSION_CONTEXT_SKILL_NAME,
      renderSkillMd({
        name: SESSION_CONTEXT_SKILL_NAME,
        description: `Repo-relevant memory matches for ${repoLeaf} (lictor-scoped, this session only)`,
        body: renderMemoryDigest(matches),
      }),
    );
  } catch (err) {
    process.stderr.write(`lictor: skill seed (memory) failed: ${(err as Error).message}\n`);
  }
}

export async function pushStat(ctx: SidecarContext): Promise<void> {
  if (!ctx.concordia || !ctx.sessionId) return;
  // 状態更新 (stat / 状態チャンネル) は best-effort。 セッション本体 (transcript
  // relay / 質問 / 入力注入) とは独立で、 ここで何が起きても主処理に波及させない。
  // 状態とセッションは「対応させる」 必要が無いので、 全 IO を 1 つの try/catch で
  // 黙って握りつぶす (誤った状態が出るより、 主処理を止めない方を優先する)。
  try {
    // active-repo が判明していればそれを基準に stat を採取. 未判明 (Claude 未起動、
    // hook 未発火、 transcript-tail 未 discover) なら wrap-start cwd フォールバック.
    const cwd = ctx.activeRepoState.lastActive ?? ctx.meta.cwd;
    const stat = gatherRepoStat(cwd);
    applyAutoTitle(ctx, stat); // auto-refresh title each cycle in case branch changed
    // v0.4: also refresh the live-state skill so claude sees the snapshot.
    if (ctx.injector) writeSessionStateSkill(ctx.injector, stat);
    await ctx.concordia.stat(ctx.sessionId, stat);
  } catch (err) {
    process.stderr.write(`lictor: pushStat best-effort failed: ${(err as Error).message}\n`);
  }
}

/**
 * 60-second background loop: active-repo relay, branch-change relay,
 * pending-tasks refresh, conflicts probe. Each step is best-effort and
 * isolated from the others.
 */
export async function pollLiveState(ctx: SidecarContext): Promise<void> {
  if (!ctx.concordia || !ctx.sessionId) return;

  // ─── active-repo relay (v0.8) ──────────────────────────────────────────
  // ホスト Claude Code の PostToolUse hook (track-active-repo.sh) が
  // `<state-dir>/active-repos-<claude-sid>.txt` に append している repo root
  // 群を読み取り、 末尾エントリ (= 直近に触れたリポ) を Concordia の
  // session.repo_path に反映する.  meta.cwd は wrap-start cwd で固定なので、
  // 親ディレクトリで wrap している多リポ運用では実際の作業箇所を反映できない.
  // この watcher で statusline と同精度に上書きする.
  const claudeSid = ctx.getClaudeSessionId?.() ?? null;
  let activeCwd = ctx.meta.cwd;
  let activeRepos: string[] = [];
  if (claudeSid) {
    const stateDir = resolveActiveReposDir();
    activeRepos = readActiveRepos(activeReposPath(stateDir, claudeSid));
    activeCwd = pickActiveRepo(activeRepos, ctx.meta.cwd);
  }
  const activeChanged = activeCwd !== ctx.activeRepoState.lastActive;
  const listChanged = !sameStringList(activeRepos, ctx.activeRepoState.lastList);
  if (activeChanged) {
    ctx.meta.cwd = activeCwd;
    if (ctx.injector) syncSessionContextSkill(ctx.injector, activeCwd);
  }
  if (activeChanged || listChanged) {
    const previous = ctx.activeRepoState.lastActive;
    const canonicalRepos = resolveActiveRepoRoots(activeRepos);
    ctx.activeRepoState.lastActive = activeCwd;
    ctx.activeRepoState.lastList = activeRepos.slice();
    try {
      await ctx.concordia.patchSession(ctx.sessionId, {
        ...(activeChanged ? withRepoOrigin({ repo_path: activeCwd }) : {}),
        active_repos: canonicalRepos,
      });
      await ctx.concordia.event(ctx.sessionId, {
        kind: "lictor.active_repo.changed",
        payload: {
          active: activeCwd,
          previous,
          repos: canonicalRepos,
        },
      });
    } catch {
      // best-effort
    }
  }

  // 残り branch / conflicts / 標題は active repo を基準に計算する。
  // gatherRepoStat は内部で全 git 失敗を握りつぶす (never-throw)、 applyAutoTitle も
  // never-throw 化済。 唯一 reject し得る branch relay の await だけを try/catch で
  // 隔離し、 何が起きても以降の pending-tasks / conflicts ステップは回す
  // (= docstring 通りステップ間独立を保証)。
  const stat = gatherRepoStat(activeCwd);
  if (activeChanged) applyAutoTitle(ctx, stat);

  // Branch relay — if the working branch changed since last seen, PATCH
  // Concordia and emit an event so other sessions/dashboards stay synced.
  if (stat.branch && stat.branch !== ctx.taskState.branch) {
    try {
      const next = await relayTask({
        client: ctx.concordia,
        sessionId: ctx.sessionId,
        injector: ctx.injector,
        state: ctx.taskState,
        branch: stat.branch,
        // Don't auto-fill desc — that's the user/claude's job via lictor cli task set.
        source: "auto",
      });
      ctx.taskState = next;
      // Conflict mark may shift on branch change; refresh title.
      applyAutoTitle(ctx, stat);
    } catch (err) {
      process.stderr.write(`lictor: pollLiveState branch relay best-effort failed: ${(err as Error).message}\n`);
    }
  }

  // Pending tasks → lictor-pending-tasks skill
  if (ctx.injector && ctx.pendingStatInstructions) {
    try {
      await refreshPendingTasksSkill(ctx.concordia, ctx.sessionId, ctx.injector, ctx.pendingStatInstructions);
    } catch {
      // ignore
    }
  }

  // Conflicts → lictor-conflicts skill + title mark
  if (ctx.injector) {
    try {
      const cs = await refreshConflictState(ctx.concordia, ctx.sessionId, ctx.injector, {
        repo: activeCwd,
        branch: stat.branch,
      });
      const changed = cs.titleMark !== ctx.conflictState.titleMark;
      ctx.conflictState = cs;
      if (changed) applyAutoTitle(ctx, stat);
    } catch {
      // ignore
    }
  }
}

function sameStringList(a: readonly string[], b: readonly string[]): boolean {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}
