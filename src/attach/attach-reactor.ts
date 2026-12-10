/**
 * attach 中の Concordia イベントの受け口.
 *
 * pty ラップの reactor と同じ `reactToEvent` を使い、 打鍵の代わりに郵便受け (ファイル) へ置く。
 * - session.inject      → 本文をそのまま積む
 * - question.answered   → 回答本文を積む (picker を打鍵で確定する経路は無い)
 * タイトル (OSC) は端末を持たないので更新しない。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { reactToEvent } from "../event-reactor.js";
import type { SidecarContext } from "../sidecar.js";
import { postMail, type MailboxPaths } from "./attach-mailbox.js";

export function createAttachDispatch(
  ctx: SidecarContext,
  mailbox: MailboxPaths,
  log: (message: string) => void,
): (message: unknown) => void {
  const post = (text: string, source: string | null, label: string): void => {
    try {
      if (postMail(mailbox, text, source)) log(`posted ${label} to mailbox (source=${source ?? "unknown"}, chars=${text.length})`);
    } catch (error) {
      log(`failed to post ${label} to mailbox (${(error as Error).message})`);
    }
  };
  return (message) => reactToEvent(message, {
    meta: ctx.meta,
    titleState: ctx.titleState,
    notifyState: ctx.notifyState,
    conflictMark: () => null,
    refreshAutoTitle: () => {},
    ownSessionId: ctx.sessionId,
    onPendingTaskHint: () => {},
    onInject: (text, source) => post(text, source, "inject"),
    onAnswerQuestion: ({ questionId, text }) => post(text, "question-answer", `answer qid=${questionId}`),
  });
}
