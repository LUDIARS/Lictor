/**
 * 受信箱の中身を claude の hook 出力へ組み立てる (純粋関数)。
 *
 * - PostToolUse / UserPromptSubmit / SessionStart: `hookSpecificOutput.additionalContext`
 * - Stop: `{ decision: "block", reason }` でターンを終わらせず、 通知へ対応させる
 *
 * 受信箱が空なら null (= hook は何も出力しない)。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import type { InboxDrain } from "./attach-inbox.js";

/** sidecar の受信箱取り出し口 (loopback 限定、 attach のときだけ 200)。 */
export const ATTACH_INBOX_DRAIN_PATH = "/v1/attach/inbox/drain";

export const DELIVERY_EVENTS = ["PostToolUse", "UserPromptSubmit", "SessionStart", "Stop"] as const;
export type DeliveryEvent = typeof DELIVERY_EVENTS[number];

export function isDeliveryEvent(value: string): value is DeliveryEvent {
  return (DELIVERY_EVENTS as readonly string[]).includes(value);
}

/** モデルへ渡す本文。 出所 (source) を添えて 1 件ずつ区切る。 */
export function renderInboxText(drain: InboxDrain): string | null {
  if (drain.items.length === 0) return null;
  const lines = [
    `[lictor/concordia] Concordia からこのセッション宛ての指示・通知が ${drain.items.length} 件届いています。`,
    "ユーザーから届いた発言と同じ扱いで、 内容に従って対応してください。",
  ];
  if (drain.dropped > 0) {
    lines.push(`(受信箱の上限を超えた古い ${drain.dropped} 件は捨てられました)`);
  }
  drain.items.forEach((item, index) => {
    lines.push("", `--- ${index + 1} (source=${item.source ?? "unknown"}, received_at=${item.received_at}) ---`, item.text);
  });
  return lines.join("\n");
}

export function buildDeliveryOutput(event: DeliveryEvent, drain: InboxDrain): Record<string, unknown> | null {
  const text = renderInboxText(drain);
  if (text === null) return null;
  if (event === "Stop") return { decision: "block", reason: text };
  return { hookSpecificOutput: { hookEventName: event, additionalContext: text } };
}
