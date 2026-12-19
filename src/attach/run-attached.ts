/**
 * `lictor attach` — 既に動いている headless claude (Remote Control の bridge セッション)
 * に Lictor を後付けする常駐プロセス.
 *
 * pty は持たず、 打鍵やコンソール操作もしない。 持つのは sidecar HTTP・Concordia 登録・
 * WebSocket・定期の状態反映だけで、 LLM への指示・通知は郵便受け (ファイル) に置く。 寿命は claude 本体の pid に結び付け、 claude が居なくなったら
 * 登録を解いて終わる。 claude 本体には一切手を出さない (kill しない)。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { gatherBaseMeta } from "../meta.js";
import { startSidecar, type SidecarContext } from "../sidecar.js";
import { newNotifyState } from "../event-reactor.js";
import { newTaskState } from "../task-relay.js";
import { PendingStatInstructions } from "../pending-stat-instructions.js";
import { PROVIDERS } from "../provider.js";
import {
  pollDiscordChannels,
  tryRegisterConcordia,
  unregisterConcordiaSession,
  type ConcordiaSlot,
} from "../concordia-session.js";
import { takeOwnerStampFromEnv } from "../session-secret.js";
import { POLL_INTERVAL_MS, pollLiveState, pushStat, STAT_INTERVAL_MS } from "../live-state.js";
import { mailboxPaths, prepareMailbox, removeMailbox, type MailboxPaths } from "./attach-mailbox.js";
import { createAttachDispatch } from "./attach-reactor.js";
import { parseAttachArgs } from "./attach-args.js";
import type { AttachTarget } from "./attach-policy.js";
import { resolveAttachRuntime } from "./attach-runtime.js";
import {
  isPidAlive,
  prepareAttachDir,
  readLiveAttachRecord,
  removeAttachRecord,
  resolveAttachDir,
  writeAttachRecord,
} from "./attach-registry.js";

/** claude 本体の生存確認の間隔。 */
const CLAUDE_WATCH_INTERVAL_MS = 5_000;
/** metadata に載せる attach の印。 Cc はこれで pty の無い Lictor だと分かる。 */
export const ATTACH_MODE = "attach";

function log(message: string): void {
  process.stderr.write(`${new Date().toISOString()} lictor-attach: ${message}\n`);
}

export async function runAttached(argv: readonly string[]): Promise<void> {
  // Consume and remove CONCORDIA_OWNER_STAMP from process.env before any work.
  const ownerStamp = takeOwnerStampFromEnv(process.env);
  const target = parseAttachArgs(argv);
  const dir = resolveAttachDir({ env: process.env, cwd: target.cwd });
  if (!dir) {
    log("workspace root unresolved; not attaching");
    process.exit(1);
  }
  prepareAttachDir(dir);
  // 同じ claude セッションに 2 つ目を起こさない (SessionStart は resume / compact でも来る)。
  const existing = readLiveAttachRecord(dir, target.claudeSessionId);
  if (existing && existing.lictor_pid !== process.pid) {
    log(`already attached (lictor_pid=${existing.lictor_pid})`);
    return;
  }
  if (!isPidAlive(target.claudePid)) {
    log(`claude pid ${target.claudePid} is not alive; not attaching`);
    return;
  }
  await attach(target, dir, ownerStamp);
}

async function attach(target: AttachTarget, dir: string, ownerStamp: string | null): Promise<void> {
  const meta = gatherBaseMeta();
  meta.cwd = target.cwd;
  meta.provider = PROVIDERS.claude.name;
  // 起動時の model / effort を pty ラップと同じ metadata キーで Concordia に載せる。
  const runtime = resolveAttachRuntime({ claudePid: target.claudePid, hookModel: target.model, env: process.env });
  log(`runtime model=${runtime.model ?? "(unknown)"} effort=${runtime.effort ?? "(unknown)"}`);
  const concordia = await tryRegisterConcordia(meta, PROVIDERS.claude, runtime, {
    transcriptPath: target.transcriptPath,
    ownerStamp,
    metadata: {
      lictor_mode: ATTACH_MODE,
      claude_session_id: target.claudeSessionId,
      claude_pid: target.claudePid,
      claude_environment_kind: target.environmentKind,
    },
  });
  if (concordia) {
    meta.session_id = concordia.id;
    meta.persona = concordia.persona;
    meta.role_label = concordia.roleLabel;
  }

  const mailbox = mailboxPaths(dir, target.claudeSessionId) as MailboxPaths;
  prepareMailbox(mailbox);
  let stop: (reason: string) => void = () => {};
  const ctx: SidecarContext = {
    meta,
    titleState: { manualOverride: null },
    concordia: concordia?.client ?? null,
    sessionId: concordia?.id ?? null,
    roleLabel: meta.role_label,
    injector: null,
    pendingStatInstructions: new PendingStatInstructions(),
    ptyWriter: null,
    notifyState: newNotifyState(),
    conflictState: { count: 0, titleMark: null },
    taskState: newTaskState(),
    activeRepoState: { lastActive: null, lastList: [] },
    askUserQuestionDisabled: false,
    getClaudeSessionId: () => target.claudeSessionId,
    getTranscript: null,
    repinTranscript: null,
    // 終了要求が来ても claude 本体は止めない。 Lictor だけが離れる。
    forceExit: () => stop("force-exit"),
    requestGracefulExit: () => stop("graceful-exit"),
    shutdown: null,
  };
  const sidecar = await startSidecar(ctx);
  if (concordia) {
    concordia.client.patchSession(concordia.id, { metadata: { lictor_port: sidecar.port } })
      .catch((err) => log(`failed to publish lictor_port (${(err as Error).message})`));
    void pollDiscordChannels(ctx, concordia.client, concordia.id);
    const dispatch = createAttachDispatch(ctx, mailbox, log);
    concordia.channel.attach({ onMessage: dispatch, onDisconnect: () => {} });
  }

  writeAttachRecord(dir, {
    claude_session_id: target.claudeSessionId,
    claude_pid: target.claudePid,
    lictor_pid: process.pid,
    port: sidecar.port,
    concordia_session_id: concordia?.id ?? null,
    cwd: target.cwd,
    started_at: meta.start_iso,
  });
  log(`attached to claude ${target.claudeSessionId} (pid=${target.claudePid}), sidecar port ${sidecar.port}${
    concordia ? `, Concordia session ${concordia.id}` : ", Concordia unavailable"}`);

  const timers = startTimers(ctx, concordia, target.claudePid, (reason) => stop(reason));
  let stopping = false;
  stop = (reason) => {
    if (stopping) return;
    stopping = true;
    log(`detaching (${reason})`);
    for (const timer of timers) clearInterval(timer);
    concordia?.channel.close();
    sidecar.close();
    removeAttachRecord(dir, target.claudeSessionId, process.pid);
    // claude が居なくなったら読む者がいないので郵便受けも片付ける。 claude が生きている
    // (Cc の終了要求で離れるだけ) なら、 未配送分を hook が渡せるよう残す。
    if (!isPidAlive(target.claudePid)) removeMailbox(mailbox);
    void unregisterConcordiaSession(concordia).finally(() => process.exit(0));
  };
  process.on("SIGINT", () => stop("SIGINT"));
  process.on("SIGTERM", () => stop("SIGTERM"));
}

function startTimers(
  ctx: SidecarContext,
  concordia: ConcordiaSlot | null,
  claudePid: number,
  stop: (reason: string) => void,
): NodeJS.Timeout[] {
  const timers = [
    setInterval(() => {
      if (!isPidAlive(claudePid)) stop("claude exited");
    }, CLAUDE_WATCH_INTERVAL_MS),
  ];
  if (concordia) {
    timers.push(setInterval(() => pushStat(ctx).catch(() => {}), STAT_INTERVAL_MS));
    timers.push(setInterval(() => pollLiveState(ctx).catch(() => {}), POLL_INTERVAL_MS));
    pushStat(ctx).catch(() => {});
    pollLiveState(ctx).catch(() => {});
  }
  return timers;
}
