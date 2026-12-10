/**
 * 郵便受けから取り出した通知を claude の hook 出力へ組み立てる (純粋関数)。
 *
 * - PostToolUse / UserPromptSubmit / SessionStart: `hookSpecificOutput.additionalContext`
 * - Stop: `{ decision: "block", reason }` でターンを終わらせず、 通知へ対応させる
 *
 * 取り出した通知が無ければ null (= hook は何も出力しない)。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import type { MailDrain } from "./attach-mailbox.js";

export const DELIVERY_EVENTS = ["PostToolUse", "UserPromptSubmit", "SessionStart", "Stop"] as const;
export type DeliveryEvent = typeof DELIVERY_EVENTS[number];

export function isDeliveryEvent(value: string): value is DeliveryEvent {
  return (DELIVERY_EVENTS as readonly string[]).includes(value);
}

/** モデルへ渡す本文。 出所 (source) を添えて 1 件ずつ区切る。 */
export function renderInboxText(drain: MailDrain): string | null {
  if (drain.items.length === 0) return null;
  const lines = [
    `[lictor/concordia] Concordia からこのセッション宛ての指示・通知が ${drain.items.length} 件届いています。`,
    "ユーザーから届いた発言と同じ扱いで、 内容に従って対応してください。",
  ];
  if (drain.dropped > 0) {
    lines.push(`(郵便受けの上限を超えた古い ${drain.dropped} 件は捨てられました)`);
  }
  drain.items.forEach((item, index) => {
    lines.push("", `--- ${index + 1} (source=${item.source ?? "unknown"}, received_at=${item.received_at}) ---`, item.text);
  });
  return lines.join("\n");
}

export function buildDeliveryOutput(event: DeliveryEvent, drain: MailDrain): Record<string, unknown> | null {
  const text = renderInboxText(drain);
  if (text === null) return null;
  if (event === "Stop") return { decision: "block", reason: text };
  return { hookSpecificOutput: { hookEventName: event, additionalContext: text } };
}
