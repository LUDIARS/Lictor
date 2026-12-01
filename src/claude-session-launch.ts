/**
 * Lictor のセッション用フォルダを claude に使わせる起動引数と設定ファイル.
 *
 * `--add-dir` は使わない。 追加フォルダには workspace trust の確認が出て、 セッション用
 * フォルダは毎回新しいので起動のたびに止まる。 skill は `--plugin-dir` で渡し、
 * セッション用フォルダを読む許可は `--settings` の permission rule で与える。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { writeFileSync } from "node:fs";
import { join } from "node:path";
import type { LictorHookSettings } from "./harness-hook.js";

export const SESSION_SETTINGS_FILENAME = "lictor-hook-settings.json";

/**
 * フォルダ配下の Read を許可する claude の permission rule。 絶対パスは `//` で始め、
 * Windows のドライブは `/c/...` の形にする。
 */
export function claudeReadRule(dir: string): string {
  const posix = dir
    .replace(/\\/g, "/")
    .replace(/^([A-Za-z]):/, (_match, drive: string) => `/${drive.toLowerCase()}`)
    .replace(/\/+$/, "");
  return `Read(//${posix.replace(/^\/+/, "")}/**)`;
}

export interface ClaudeSessionLaunchInput {
  sessionDir: string;
  pluginDir: string;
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
  const args = ["--plugin-dir", input.pluginDir, ...input.userArgs];
  // hook が要らない起動では、 呼び出し元の --settings を上書きしない。
  const userSettings = input.userArgs.some((a) => a === "--settings" || a.startsWith("--settings="));
  if (!input.hooks && userSettings) return { args, hooksWired: false, settingsError: null };
  try {
    const settings = {
      ...(input.hooks?.() ?? {}),
      permissions: { allow: [claudeReadRule(input.sessionDir)] },
    };
    const path = join(input.sessionDir, SESSION_SETTINGS_FILENAME);
    writeFileSync(path, JSON.stringify(settings, null, 2), "utf8");
    return { args: [...args, "--settings", path], hooksWired: input.hooks !== null, settingsError: null };
  } catch (error) {
    return { args, hooksWired: false, settingsError: (error as Error).message };
  }
}
