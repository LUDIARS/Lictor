/**
 * Lictor のセッション用フォルダの置き場所.
 *
 * `~/.claude` の下には作らない。 claude に渡すのは起動のたびに新しいフォルダなので、
 * claude の設定領域を汚し続けるうえ、 追加フォルダとして渡すと毎回 workspace trust の
 * 確認が出る (既定は終了)。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { join } from "node:path";

const SESSIONS_ROOT_PARTS = [".lictor", "sessions"] as const;

/** `<home>/.lictor/sessions` — 全セッション用フォルダの親。 */
export function lictorSessionsRoot(home: string): string {
  return join(home, ...SESSIONS_ROOT_PARTS);
}
