/**
 * 登録済みセッションの Concordia WebSocket 1 本分.
 *
 * 登録直後に開き、 reactor ができたら attach する。 接続は張り替えない — 張り替えると
 * 旧接続に届いた分と、 切替の隙間に流れた分が失われる。
 *
 * @implements SPEC-SESSION-EVENT-HOLD (spec/feature/session-event-hold.md)
 */

import type { ConcordiaClient } from "./concordia.js";
import {
  createSessionEventRelay,
  type SessionEventRelayOptions,
  type SessionEventSink,
} from "./session-event-relay.js";

export interface SessionChannel {
  /** 最初の接続が成立するまで待つ。 失敗・時間切れは false (起動は止めない)。 */
  waitUntilOpen: (timeoutMs: number) => Promise<boolean>;
  /** dispatch の準備完了。 保持分を流し、 以降のイベントを sink へ渡す。 */
  attach: (sink: SessionEventSink) => void;
  /** 接続を閉じる。 流せなかった保持分は捨てて知らせる。 */
  close: () => void;
}

export function openSessionChannel(
  client: Pick<ConcordiaClient, "openLiveness">,
  sessionId: string,
  enrollment: string | null,
  options: Omit<SessionEventRelayOptions, "sessionId">,
): SessionChannel {
  const relay = createSessionEventRelay({ ...options, sessionId });
  const liveness = client.openLiveness(sessionId, enrollment, relay.receive, relay.disconnected);
  return {
    waitUntilOpen: (timeoutMs) => liveness.whenOpen(timeoutMs),
    attach: relay.attach,
    close: () => {
      relay.stop();
      liveness.close();
    },
  };
}
