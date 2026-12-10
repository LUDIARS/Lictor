/**
 * bridge attach の郵便受け (ファイル)。
 *
 * attach 中の Lictor と、 そのセッションの LLM とのやりとりはファイルで行う。 pty への
 * 打鍵やコンソール操作はしない。 Lictor は Concordia から届いた指示・通知を 1 件 1 ファイルで
 * `<attach-dir>/<claude-session-id>/inbox/` に置くだけで、 取り出しは LLM 側
 * (`lictor cli attach-deliver` hook、 または LLM がフォルダを直接読む) が行う。
 * 取り出した分は `delivered/` へ移す。 rename を取り出しの印にするので、 hook が並んで
 * 走っても同じ通知を二度渡さない。 Lictor が落ちても未配送の分は残る。
 *
 * @implements SPEC-BRIDGE-ATTACH (spec/feature/bridge-session-attach.md)
 */

import { mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { isValidClaudeSessionId } from "./attach-policy.js";

/** 1 件の本文の上限 (文字)。 超えた分は切り詰めて印を付ける。 */
export const MAIL_ITEM_MAX_CHARS = 16_000;
/** inbox に溜める件数の上限。 超えたら古いものから捨て、 捨てた数を次の 1 件に記す。 */
export const MAILBOX_MAX_ITEMS = 50;
/** delivered に残す件数 (後から読み返す用)。 */
export const DELIVERED_KEEP = 50;

const MAIL_FILE_RE = /^\d{13}-\d+-\d+\.json$/;

export interface MailItem {
  text: string;
  source: string | null;
  received_at: string;
  /** この 1 件を置くために捨てた古い通知の数。 */
  dropped_before?: number;
}

export interface MailDrain {
  items: MailItem[];
  /** 上限を超えて捨てた件数の合計。 */
  dropped: number;
}

export interface MailboxPaths {
  root: string;
  inbox: string;
  delivered: string;
}

export function mailboxPaths(attachDir: string, claudeSessionId: string): MailboxPaths | null {
  if (!isValidClaudeSessionId(claudeSessionId)) return null;
  const root = join(attachDir, claudeSessionId);
  return { root, inbox: join(root, "inbox"), delivered: join(root, "delivered") };
}

export function prepareMailbox(paths: MailboxPaths): void {
  mkdirSync(paths.inbox, { recursive: true });
  mkdirSync(paths.delivered, { recursive: true });
}

/** ファイル名 (時刻-pid-連番) の昇順 = 届いた順。 */
function mailFiles(dir: string): string[] {
  try {
    return readdirSync(dir).filter((name) => MAIL_FILE_RE.test(name)).sort();
  } catch {
    return [];
  }
}

let sequence = 0;

/** 1 件を inbox に置く。 空白だけの本文は置かない。 置いたら true。 */
export function postMail(
  paths: MailboxPaths,
  text: string,
  source: string | null,
  now: Date = new Date(),
  maxItems: number = MAILBOX_MAX_ITEMS,
): boolean {
  if (!text.trim()) return false;
  prepareMailbox(paths);
  const pending = mailFiles(paths.inbox);
  const overflow = pending.slice(0, Math.max(0, pending.length - maxItems + 1));
  for (const name of overflow) rmSync(join(paths.inbox, name), { force: true });
  const item: MailItem = {
    text: text.length > MAIL_ITEM_MAX_CHARS ? `${text.slice(0, MAIL_ITEM_MAX_CHARS)}\n…(truncated)` : text,
    source,
    received_at: now.toISOString(),
    ...(overflow.length > 0 ? { dropped_before: overflow.length } : {}),
  };
  sequence += 1;
  const name = `${String(now.getTime()).padStart(13, "0")}-${process.pid}-${sequence}.json`;
  // 書きかけを読ませないよう、 inbox の外で書いてから移す。
  const tmp = join(paths.root, `${name}.tmp`);
  writeFileSync(tmp, JSON.stringify(item, null, 2), "utf8");
  renameSync(tmp, join(paths.inbox, name));
  return true;
}

function parseMail(raw: string): MailItem | null {
  try {
    const value = JSON.parse(raw) as Partial<MailItem>;
    if (typeof value.text !== "string" || typeof value.received_at !== "string") return null;
    return {
      text: value.text,
      source: typeof value.source === "string" ? value.source : null,
      received_at: value.received_at,
      ...(Number.isSafeInteger(value.dropped_before) ? { dropped_before: value.dropped_before } : {}),
    };
  } catch {
    return null;
  }
}

/** inbox の全件を delivered へ移して返す。 他の取り出しが先に移した分は含めない。 */
export function takeMail(paths: MailboxPaths): MailDrain {
  const items: MailItem[] = [];
  let dropped = 0;
  for (const name of mailFiles(paths.inbox)) {
    const target = join(paths.delivered, name);
    try {
      mkdirSync(paths.delivered, { recursive: true });
      renameSync(join(paths.inbox, name), target);
    } catch {
      continue; // 別の hook が先に取り出した
    }
    let raw = "";
    try {
      raw = readFileSync(target, "utf8");
    } catch {
      continue;
    }
    const item = parseMail(raw);
    if (!item) continue;
    items.push(item);
    dropped += item.dropped_before ?? 0;
  }
  pruneDelivered(paths);
  return { items, dropped };
}

function pruneDelivered(paths: MailboxPaths, keep: number = DELIVERED_KEEP): void {
  const delivered = mailFiles(paths.delivered);
  for (const name of delivered.slice(0, Math.max(0, delivered.length - keep))) {
    rmSync(join(paths.delivered, name), { force: true });
  }
}

/** claude が終わった後に郵便受けごと片付ける。 */
export function removeMailbox(paths: MailboxPaths): void {
  rmSync(paths.root, { recursive: true, force: true });
}
