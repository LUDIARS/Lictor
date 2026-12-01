/**
 * Lictor のセッション用フォルダを claude に使わせる起動引数と設定ファイル.
 *
 * claude は未 trust の追加フォルダに確認画面を出し、 既定は終了する。 `--add-dir` は
 * 人間が trust 済みのワークスペース配下にあるときだけ渡す。 Lictor は trust を書き込まない。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { writeFileSync } from "node:fs";
import { join } from "node:path";
import {
  type ClaudeJsonFs,
  comparableProjectKey,
  defaultClaudeJsonFs,
  loadClaudeJson,
  normalizeProjectKey,
  resolveClaudeJsonPath,
} from "./claude-json.js";
import type { LictorHookSettings } from "./harness-hook.js";

export const SESSION_SETTINGS_FILENAME = "lictor-hook-settings.json";

/**
 * claude の設定で、 ワークスペースルート自体が trust 済みか (読むだけ)。
 * 設定が無い・壊れている場合は false。
 */
export function isWorkspaceTrusted(
  workspaceRoot: string,
  claudeJsonPath: string = resolveClaudeJsonPath(),
  fsApi: ClaudeJsonFs = defaultClaudeJsonFs,
): boolean {
  try {
    const doc = loadClaudeJson(claudeJsonPath, fsApi);
    if (!doc) return false;
    const wanted = comparableProjectKey(normalizeProjectKey(workspaceRoot));
    return Object.entries(doc.projects).some(([key, entry]) =>
      comparableProjectKey(key.replace(/\\/g, "/")) === wanted
      && entry?.hasTrustDialogAccepted === true);
  } catch {
    return false;
  }
}

export interface ClaudeSessionLaunchInput {
  sessionDir: string;
  /** セッション用フォルダを claude の追加フォルダにするか (trust 済みのときだけ true)。 */
  addSessionDir: boolean;
  /** ユーザ / 呼び出し元が渡した provider 引数。 */
  userArgs: readonly string[];
  /** Lictor の hook 設定。 Concordia が無い起動では null。 */
  hooks: (() => LictorHookSettings) | null;
}

export interface ClaudeSessionLaunch {
  args: string[];
  /** hook 設定を claude に渡せたか。 */
  hooksWired: boolean;
  /** 設定ファイルを書けなかった理由。 書けた / 書かない場合は null。 */
  settingsError: string | null;
}

export function prepareClaudeSessionLaunch(input: ClaudeSessionLaunchInput): ClaudeSessionLaunch {
  const args = input.addSessionDir
    ? ["--add-dir", input.sessionDir, ...input.userArgs]
    : [...input.userArgs];
  if (!input.hooks) return { args, hooksWired: false, settingsError: null };
  try {
    const path = join(input.sessionDir, SESSION_SETTINGS_FILENAME);
    writeFileSync(path, JSON.stringify(input.hooks(), null, 2), "utf8");
    return { args: [...args, "--settings", path], hooksWired: true, settingsError: null };
  } catch (error) {
    return { args, hooksWired: false, settingsError: (error as Error).message };
  }
}
