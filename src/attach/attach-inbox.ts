/**
 * bridge attach の受信箱.
 *
 * pty を持たない attach では Concordia からの inject を打鍵できない。 代わりにここへ積み、
 * claude の hook (`lictor cli attach-deliver`) が sidecar 経由で取り出して
 * additionalContext / Stop の継続理由としてモデルへ渡す。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

/** 1 件の本文の上限 (文字)。 超えた分は切り詰めて印を付ける。 */
export const INBOX_ITEM_MAX_CHARS = 16_000;
/** 保持する件数の上限。 超えたら古いものから捨て、 捨てた数を数える。 */
export const INBOX_MAX_ITEMS = 50;

export interface InboxItem {
  text: string;
  source: string | null;
  received_at: string;
}

export interface InboxDrain {
  items: InboxItem[];
  /** 上限を超えて捨てた件数。 */
  dropped: number;
}

export class AttachInbox {
  private items: InboxItem[] = [];
  private dropped = 0;

  constructor(private readonly maxItems: number = INBOX_MAX_ITEMS) {}

  /** 空白だけの本文は積まない。 積んだら true。 */
  push(text: string, source: string | null, now: Date = new Date()): boolean {
    if (!text.trim()) return false;
    const body = text.length > INBOX_ITEM_MAX_CHARS
      ? `${text.slice(0, INBOX_ITEM_MAX_CHARS)}\n…(truncated)`
      : text;
    if (this.items.length >= this.maxItems) {
      this.items.shift();
      this.dropped += 1;
    }
    this.items.push({ text: body, source, received_at: now.toISOString() });
    return true;
  }

  /** 全件を取り出して空にする。 */
  drain(): InboxDrain {
    const out = { items: this.items, dropped: this.dropped };
    this.items = [];
    this.dropped = 0;
    return out;
  }

  get size(): number {
    return this.items.length;
  }
}
