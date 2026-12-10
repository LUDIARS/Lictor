/**
 * attach 中の Concordia イベントの受け口.
 *
 * pty ラップの reactor と同じ `reactToEvent` を使い、 打鍵の代わりに受信箱へ積む。
 * - session.inject      → 本文をそのまま積む
 * - question.answered   → 回答本文を積む (picker を打鍵で確定する経路は無い)
 * タイトル (OSC) は端末を持たないので更新しない。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { reactToEvent } from "../event-reactor.js";
import type { SidecarContext } from "../sidecar.js";
import type { AttachInbox } from "./attach-inbox.js";

export function createAttachDispatch(
  ctx: SidecarContext,
  inbox: AttachInbox,
  log: (message: string) => void,
): (message: unknown) => void {
  return (message) => reactToEvent(message, {
    meta: ctx.meta,
    titleState: ctx.titleState,
    notifyState: ctx.notifyState,
    conflictMark: () => null,
    refreshAutoTitle: () => {},
    ownSessionId: ctx.sessionId,
    onPendingTaskHint: () => {},
    onInject: (text, source) => {
      if (inbox.push(text, source)) log(`queued inject (source=${source ?? "unknown"}, chars=${text.length})`);
    },
    onAnswerQuestion: ({ questionId, text }) => {
      if (inbox.push(text, "question-answer")) log(`queued answer (qid=${questionId}, chars=${text.length})`);
    },
  });
}
