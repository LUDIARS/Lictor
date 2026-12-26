/**
 * inject の届かなさを Concordia の session_events へ残す口.
 *
 * Concordia は inject を一度流すだけで受け取りを確認しない。 Lictor が届けられずに
 * 捨てたものは、 ここから知らせない限り Cc 側からは 「届いた」 ように見える。
 * 本文は載せない (件の特定に要る source / 文字数 / 理由だけ)。
 *
 * @implements SPEC-SESSION-EVENT-HOLD (spec/feature/session-event-hold.md)
 */

import type { ConcordiaEventPayload } from "./concordia-types.js";

export const INJECT_DROPPED_KIND = "lictor.inject.dropped";

/** 捨てた場所。 attach 前の保持 / reactor への受け渡し / 起動直後の保留 / 質問・許可を待つ間の保留 / pty への書き込み。 */
export type InjectDropStage = "pre_attach" | "dispatch" | "startup_gate" | "question_gate" | "delivery";

export type InjectDropReason =
  | "hold_queue_full"
  | "hold_expired"
  | "session_ending"
  | "pty_not_attached"
  | "delivery_failed";

export interface InjectDrop {
  stage: InjectDropStage;
  reason: InjectDropReason;
  /** 捨てた配送イベントの種別 (`session.inject` / `question.answered` など)。 */
  eventType: string;
  source: string | null | undefined;
  /** 本文の文字数。 本文を持たないイベントは null。 */
  chars: number | null;
}

export interface InjectReportTarget {
  client: { event: (sessionId: string, event: ConcordiaEventPayload) => Promise<unknown> };
  sessionId: string;
}

export type InjectReporter = (kind: string, payload: Record<string, unknown>) => void;

/**
 * Concordia 由来の `source` を診断行や event に載せるための整形。
 *
 * stderr は wrapper の実端末に直結しているため、 生の source をそのまま流すと
 * リモートイベントが ESC/CSI を送り込んで端末を操作できてしまう (osc.ts の
 * `sanitizeTitle` と同じ信頼境界)。 C0/DEL を落とし、 診断目的に十分な長さで cap する。
 */
export function logSafeSource(source: string | null | undefined): string {
  if (typeof source !== "string" || source.length === 0) return "?";
  // eslint-disable-next-line no-control-regex -- C0/DEL を意図的に対象にしている
  const stripped = source.replace(/[\x00-\x1f\x7f]/g, "");
  return stripped.length === 0 ? "?" : stripped.slice(0, 120);
}

/**
 * session event を best-effort で送る関数を作る。 Concordia 不通・未登録なら
 * stderr のログだけで degrade する。
 */
export function createInjectReporter(
  target: () => InjectReportTarget | null,
  providerName: string,
  log: (message: string) => void = (message) => process.stderr.write(`lictor: ${message}\n`),
): InjectReporter {
  return (kind, payload) => {
    const current = target();
    if (!current) return;
    const failed = (error: unknown): void => {
      log(`failed to report ${kind} to Concordia: ${(error as Error)?.message ?? String(error)}`);
    };
    try {
      void current.client
        .event(current.sessionId, { kind, payload: { ...payload, provider: providerName } })
        .catch(failed);
    } catch (error) {
      failed(error);
    }
  };
}

/** `lictor.inject.dropped` の payload。 本文は受け取らない型にしてある。 */
export function injectDropPayload(drop: InjectDrop): Record<string, unknown> {
  return {
    stage: drop.stage,
    reason: drop.reason,
    event_type: drop.eventType,
    source: typeof drop.source === "string" ? logSafeSource(drop.source) : null,
    chars: drop.chars,
  };
}
