/**
 * Concordia へのセッション登録・登録解除と、 登録直後の Discord channel 取得。
 * pty ラップ (wrap.ts) と bridge attach (attach/run-attached.ts) の両方から使う。
 * どれも best-effort で、 Concordia が落ちていても呼び出し元を止めない。
 */

import { randomUUID } from "node:crypto";
import type { Meta } from "./meta.js";
import type { SidecarContext } from "./sidecar.js";
import { ConcordiaClient, loadConcordiaConfig } from "./concordia.js";
import { openSessionChannel, type SessionChannel } from "./session-channel.js";
import { createInjectReporter, INJECT_DROPPED_KIND, injectDropPayload } from "./inject-report.js";
import { concordiaSpawnSessionMetadata } from "./spawn-context.js";
import { delegationSessionMetadata } from "./delegation-inject.js";
import { gatherRepoStat } from "./stat.js";
import { withRepoOrigin } from "./repo-origin.js";
import { redactSecrets } from "./session-secret.js";
import type { ProviderConfig } from "./provider.js";
import type { ProviderRuntimeMetadata } from "./provider-runtime-metadata.js";

/** 登録直後に WebSocket の接続成立を待つ上限 (ms)。 超えても起動は続ける。 */
const SESSION_CHANNEL_OPEN_WAIT_MS = 1_000;

export interface ConcordiaSlot {
  client: ConcordiaClient;
  id: string;
  /** Spawn identity already registered with Concordia; never log this value. */
  enrollment: string | null;
  persona: Meta["persona"];
  roleLabel: string | null;
  /** Opened right after registration; wrap.ts attaches the reactor once ctx is built. */
  channel: SessionChannel;
  /** Session auth headers backed by in-memory session_secret (never serializes raw secret). */
  getSessionAuthHeaders: () => Record<string, string>;
}

export async function unregisterConcordiaSession(concordia: ConcordiaSlot | null): Promise<void> {
  if (!concordia) return;
  try {
    const reply = await concordia.client.unregister(concordia.id);
    if (!reply?.report) return;
    const text = typeof reply.report === "string"
      ? reply.report
      : JSON.stringify(reply.report, null, 2);
    process.stderr.write(`\nlictor: Concordia session report\n${text}\n`);
  } catch {
    // Concordia cleanup is best-effort; the wrapped process is already ending.
  }
}

/** 登録の追加指定 (bridge attach・端末起動の本人の印・テスト用 env)。 */
export interface ConcordiaRegistrationExtras {
  /** claude が書いている transcript JSONL。 分かっているときだけ渡す。 */
  transcriptPath?: string | null;
  /** metadata に足す値。 既定の値より後に重ねる。 */
  metadata?: Record<string, unknown>;
  /** 端末起動時に取り出した本人の印。 enrollment === null のときだけヘッダー送信する。 */
  ownerStamp?: string | null;
  /** 登録判定に使う env (既定は process.env)。 */
  env?: NodeJS.ProcessEnv;
}

export async function tryRegisterConcordia(
  meta: Meta,
  provider: ProviderConfig,
  runtimeMetadata: ProviderRuntimeMetadata,
  extras: ConcordiaRegistrationExtras = {},
): Promise<ConcordiaSlot | null> {
  const env = extras.env ?? process.env;
  const cfg = loadConcordiaConfig(env);
  if (!cfg.enabled) return null;
  const client = new ConcordiaClient(cfg);
  const id = `lictor-${randomUUID()}`;
  const spawnMetadata = concordiaSpawnSessionMetadata(env);
  const enrollment = spawnMetadata.concordia_spawn_id ?? null;
  const ownerStamp = enrollment === null ? (extras.ownerStamp ?? null) : null;
  try {
    const stat0 = gatherRepoStat(meta.cwd);
    const registered = await client.register(
      withRepoOrigin({
        id,
        provider: provider.concordiaProvider,
        repo_path: meta.cwd,
        host: meta.hostname,
        branch: stat0.branch ?? undefined,
        ...(extras.transcriptPath ? { transcript_path: extras.transcriptPath } : {}),
        metadata: {
          lictor_pid: meta.lictor_pid,
          parent_pid: meta.parent_pid,
          wt_session: meta.wt_session,
          start_iso: meta.start_iso,
          platform: meta.platform,
          wrapped_by: "lictor",
          ...runtimeMetadata,
          // delegation spawn 由来なら run 識別子を載せる。Concordia が run↔子セッションを
          // 決定的に紐付け (child_session_id を焼く) → inject / 外注リスト紐付けが機能する。
          ...delegationSessionMetadata(env),
          // Cc からの interactive spawn なら一意 id + cwd 指定有無を返す。
          // Concordia はこれを根拠に対象セッションだけへ project 特定 instruction を inject する。
          ...spawnMetadata,
          ...extras.metadata,
        },
      }),
      ownerStamp ? { ownerStamp } : undefined,
    );
    const report = createInjectReporter(
      () => ({ client, sessionId: registered.id }),
      provider.name,
    );
    const channel = openSessionChannel(client, registered.id, enrollment, {
      onDrop: (drop) => report(INJECT_DROPPED_KIND, injectDropPayload(drop)),
      log: (m) => process.stderr.write(`lictor: ${m}\n`),
    });
    // Cc は登録の少し後に最初の inject を一度だけ流す。 後続の同期処理で接続が
    // 遅れないよう、 成立を (上限付きで) 待ってから進む。
    await channel.waitUntilOpen(SESSION_CHANNEL_OPEN_WAIT_MS);
    return {
      client,
      id: registered.id,
      enrollment,
      persona: registered.persona,
      roleLabel: registered.roleLabel,
      channel,
      getSessionAuthHeaders: () => client.sessionAuthHeaders(registered.id),
    };
  } catch (err) {
    const safeMessage = redactSecrets((err as Error).message, [ownerStamp]);
    process.stderr.write(
      `lictor: Concordia registration failed (${safeMessage}); ` +
        `continuing without coordinator integration.\n`,
    );
    return null;
  }
}

/**
 * 自分の Discord channel ID 群を Concordia から取得して ctx.meta.discord に
 * 保持する (spec/discord-lictor-relay.md §3)。session channel の作成は
 * session.started event 経由で非同期なので、session_channel_id が埋まるまで
 * 指数バックオフでリトライする (上限 ~30s)。meta channel ID だけ先に取れた
 * 場合もその時点で保持し、chitchat/consultation 等の relay は即 deterministic
 * になる。best-effort — 失敗は無視 (Concordia 側の従来 routing に degrade)。
 */
export async function pollDiscordChannels(
  ctx: SidecarContext,
  client: ConcordiaClient,
  sessionId: string,
): Promise<void> {
  let delay = 500;
  for (let attempt = 0; attempt < 8; attempt++) {
    try {
      const channels = await client.discordChannels(sessionId);
      ctx.meta.discord = channels;
      if (channels.session_channel_id) return; // 揃ったら終了
    } catch {
      // Concordia 無効 / endpoint 未対応 (古い Concordia) — degrade して打ち切る
      return;
    }
    await new Promise((r) => setTimeout(r, delay));
    delay = Math.min(delay * 2, 5000);
  }
}
