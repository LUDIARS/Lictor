/**
 * dispatch の準備ができる前に届いた Concordia の配送イベントを保持するリレー.
 *
 * Concordia は登録応答の 1.5 秒後に最初の inject を一度だけ流す。 reactor は
 * sidecar / skill / ctx の準備後にしか組めないので、 その間に届いた分をここで持ち、
 * attach された時点で到着順に流す。 attach 後は素通しする。
 *
 * 保持するのは自セッション宛ての配送イベントと直近の `hello` だけ。 `/ws` は全
 * セッションのイベントを流すため、 それ以外まで持つと配送分が押し出される。
 * `hello` は SessionCollaboration が接続成立と全件再取得の合図に使う。
 *
 * @implements SPEC-SESSION-EVENT-HOLD (spec/feature/session-event-hold.md)
 */

import type { InjectDrop, InjectDropReason, InjectDropStage } from "./inject-report.js";

/** 保持できる配送イベント数。 超えた分は古いものから捨てて知らせる。 */
export const DEFAULT_MAX_HELD_EVENTS = 50;

/** attach を待てる時間 (ms)。 超えた配送イベントは捨てて知らせる。 */
export const DEFAULT_MAX_HELD_MS = 120_000;

/** 自セッション宛てだけを扱う配送イベントと、 宛先を持つ field。 */
const DELIVERY_TARGET_FIELDS: ReadonlyMap<string, string> = new Map([
  ["session.inject", "target_session_id"],
  ["question.answered", "target_session_id"],
  ["taskflow.completion_detected", "session_id"],
]);

export interface SessionEventSink {
  onMessage: (message: unknown) => void;
  onDisconnect?: () => void;
}

export interface SessionEventRelay {
  /** WS で受けた 1 件。 attach 前は保持、 後は sink へ流す。 */
  receive: (message: unknown) => void;
  /** WS の切断。 */
  disconnected: () => void;
  /** dispatch の準備完了。 保持分を到着順に流し、 以降は素通しする。 */
  attach: (sink: SessionEventSink) => void;
  /** 終了。 流せなかった保持分は捨てて知らせる。 */
  stop: () => void;
}

export interface SessionEventRelayOptions {
  sessionId: string;
  /** 配送イベントを捨てるたびに呼ぶ。 */
  onDrop: (drop: InjectDrop) => void;
  maxHeld?: number;
  maxHeldMs?: number;
  now?: () => number;
  log?: (message: string) => void;
}

interface Delivery {
  message: Record<string, unknown>;
  eventType: string;
}

interface HeldDelivery extends Delivery {
  receivedAt: number;
}

export function createSessionEventRelay(opts: SessionEventRelayOptions): SessionEventRelay {
  const now = opts.now ?? Date.now;
  const maxHeld = opts.maxHeld ?? DEFAULT_MAX_HELD_EVENTS;
  const maxHeldMs = opts.maxHeldMs ?? DEFAULT_MAX_HELD_MS;
  const held: HeldDelivery[] = [];
  let hello: unknown = null;
  let sink: SessionEventSink | null = null;
  let stopped = false;
  let expiryTimer: NodeJS.Timeout | null = null;

  const asDelivery = (message: unknown): Delivery | null => {
    if (!isRecord(message) || typeof message.type !== "string") return null;
    const field = DELIVERY_TARGET_FIELDS.get(message.type);
    if (!field || message[field] !== opts.sessionId) return null;
    return { message, eventType: message.type };
  };

  const drop = (
    delivery: Delivery,
    reason: InjectDropReason,
    stage: InjectDropStage = "pre_attach",
  ): void => {
    const { message, eventType } = delivery;
    const body = eventType === "question.answered" ? message.answer_text : message.text;
    opts.log?.(`session event relay: dropped ${eventType} (reason=${reason})`);
    try {
      opts.onDrop({
        stage,
        reason,
        eventType,
        source: typeof message.source === "string" ? message.source : null,
        chars: typeof body === "string" ? body.length : null,
      });
    } catch {
      /* 通知は best-effort。 */
    }
  };

  const clearExpiry = (): void => {
    if (expiryTimer) clearTimeout(expiryTimer);
    expiryTimer = null;
  };

  const expire = (): void => {
    clearExpiry();
    while (held.length > 0 && now() - held[0].receivedAt >= maxHeldMs) {
      drop(held.shift() as HeldDelivery, "hold_expired");
    }
    scheduleExpiry();
  };

  function scheduleExpiry(): void {
    if (expiryTimer || held.length === 0) return;
    expiryTimer = setTimeout(expire, Math.max(0, held[0].receivedAt + maxHeldMs - now()));
    expiryTimer.unref?.();
  }

  const forward = (message: unknown): void => {
    try {
      sink?.onMessage(message);
    } catch (error) {
      opts.log?.(`session event relay: dispatch failed: ${(error as Error).message}`);
      const delivery = asDelivery(message);
      if (delivery) drop(delivery, "delivery_failed", "dispatch");
    }
  };

  return {
    receive: (message) => {
      if (stopped) {
        const late = asDelivery(message);
        if (late) drop(late, "session_ending", "dispatch");
        return;
      }
      if (sink) {
        forward(message);
        return;
      }
      if (isRecord(message) && message.type === "hello") {
        hello = message;
        return;
      }
      const delivery = asDelivery(message);
      if (!delivery) return;
      if (held.length >= maxHeld) drop(held.shift() as HeldDelivery, "hold_queue_full");
      held.push({ ...delivery, receivedAt: now() });
      scheduleExpiry();
      opts.log?.(
        `session event relay: holding ${delivery.eventType} until dispatch is ready (held=${held.length})`,
      );
    },
    disconnected: () => {
      if (sink) sink.onDisconnect?.();
      // 切れた接続の hello は無効。 再接続すれば新しい hello が届く。
      else hello = null;
    },
    attach: (next) => {
      if (stopped) return;
      expire();
      clearExpiry();
      sink = next;
      if (hello !== null) forward(hello);
      hello = null;
      const items = held.splice(0, held.length);
      if (items.length > 0) {
        opts.log?.(`session event relay: dispatch ready; releasing ${items.length} held event(s)`);
      }
      for (const item of items) forward(item.message);
    },
    stop: () => {
      if (stopped) return;
      stopped = true;
      clearExpiry();
      hello = null;
      sink = null;
      for (const item of held.splice(0, held.length)) drop(item, "session_ending");
    },
  };
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null;
}
