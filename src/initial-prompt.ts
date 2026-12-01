/**
 * 最初の依頼文を打鍵せず起動引数で渡す.
 *
 * PTY への打鍵は TUI が入力を受け付けていないと本文ごと消える。 起動引数なら
 * wrapped CLI 自身が受け取るので、 起動の進み具合に依存しない。
 *
 * このモジュールは env が指す依頼文ファイルを検査し、 Lictor セッションディレクトリ
 * (claude へ `--add-dir` 済み) へ複製して、 その複製を読ませる短い位置引数を組む。
 * 呼び出し元はセッション id を起動前に知れないため、 受け取るファイルはどこにあっても
 * よく、 引数に載る path だけがセッションディレクトリ配下になる。 本文は引数に載せない
 * (Windows の cmd.exe 経由は 8191 文字上限と引用崩れがある)。
 *
 * @implements SPEC-INITIAL-PROMPT-ARG (spec/feature/initial-prompt-launch-arg.md)
 */

import { readFileSync, statSync, writeFileSync } from "node:fs";
import { isAbsolute, join } from "node:path";
import { sanitizeDelegationPrompt } from "./delegation-inject.js";
import type { ProviderConfig } from "./provider.js";

/** 依頼文ファイルの path を渡す env 名。 */
export const INITIAL_PROMPT_ENV = "LICTOR_INITIAL_PROMPT_FILE";

/** 依頼文ファイルの上限 (バイト)。 超えたら切り詰めず従来経路に戻す。 */
export const MAX_INITIAL_PROMPT_BYTES = 64 * 1024;

/** セッションディレクトリ内の複製ファイル名。 */
export const INITIAL_PROMPT_FILENAME = "initial-prompt.md";

const INSTRUCTION_PREFIX = "次のファイルを読み、その依頼に従ってください: ";

/** cmd.exe が引用の内側でも解釈し得る文字と改行。 引数に載せる path に含めない。 */
const UNSAFE_ARGUMENT_CHARS = /["%\r\n]/;

export type InitialPromptFallbackReason =
  | "provider-unsupported"
  | "session-dir-missing"
  | "args-already-end-options"
  | "path-not-absolute"
  | "file-not-found"
  | "not-a-file"
  | "file-too-large"
  | "file-unreadable"
  | "invalid-utf8"
  | "empty"
  | "unsafe-session-path"
  | "stage-failed";

export type InitialPromptPlan =
  /** 指定なし。 */
  | { kind: "none" }
  /** 起動引数で渡す。 `args` は provider 引数の末尾に置く。 */
  | { kind: "argument"; args: string[]; text: string; stagedPath: string }
  /** 引数を足さず従来どおり起動する。 本文は従来の打鍵経路で届ける。 */
  | { kind: "fallback"; reason: InitialPromptFallbackReason };

export interface PlanInitialPromptInput {
  env: NodeJS.ProcessEnv;
  provider: Pick<ProviderConfig, "initialPromptArgs">;
  /** Lictor セッションディレクトリ。 持たない起動では null。 */
  sessionDir: string | null;
  /** ユーザ / 呼び出し元が渡した provider 引数。 */
  userArgs: readonly string[];
}

/** 依頼文の比較・保存に使う正規形 (端末制御を除き、 改行を LF に揃え、 前後の空白を落とす)。 */
export function normalizePromptText(raw: string): string {
  return sanitizeDelegationPrompt(raw).trim();
}

/** env の値から C0 / DEL を除いた path。 未指定・空なら null。 */
export function initialPromptSourcePath(env: NodeJS.ProcessEnv): string | null {
  // eslint-disable-next-line no-control-regex -- C0/DEL を意図的に対象にしている
  const path = env[INITIAL_PROMPT_ENV]?.replace(/[\x00-\x1f\x7f]/g, "").trim();
  return path ? path : null;
}

type SourceRead =
  | { ok: true; text: string }
  | { ok: false; reason: InitialPromptFallbackReason };

function readSource(path: string): SourceRead {
  if (!isAbsolute(path)) return { ok: false, reason: "path-not-absolute" };
  let bytes: Buffer;
  try {
    const stat = statSync(path, { throwIfNoEntry: false });
    if (!stat) return { ok: false, reason: "file-not-found" };
    // 通常ファイル以外 (ディレクトリ・FIFO・デバイス) は読みに行かない。
    if (!stat.isFile()) return { ok: false, reason: "not-a-file" };
    if (stat.size > MAX_INITIAL_PROMPT_BYTES) return { ok: false, reason: "file-too-large" };
    bytes = readFileSync(path);
  } catch {
    return { ok: false, reason: "file-unreadable" };
  }
  // stat の後に書き足されていても上限を守る。
  if (bytes.length > MAX_INITIAL_PROMPT_BYTES) return { ok: false, reason: "file-too-large" };
  let decoded: string;
  try {
    decoded = new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return { ok: false, reason: "invalid-utf8" };
  }
  const text = normalizePromptText(decoded);
  return text ? { ok: true, text } : { ok: false, reason: "empty" };
}

/**
 * 依頼文を起動引数で渡せるかを決め、 渡せるならセッションディレクトリへ複製する。
 * 例外は投げない (依頼文の受け渡しに失敗してもセッションは起動する)。
 */
export function planInitialPrompt(input: PlanInitialPromptInput): InitialPromptPlan {
  const sourcePath = initialPromptSourcePath(input.env);
  if (!sourcePath) return { kind: "none" };
  const fallback = (reason: InitialPromptFallbackReason): InitialPromptPlan =>
    ({ kind: "fallback", reason });

  const toArgs = input.provider.initialPromptArgs;
  if (!toArgs) return fallback("provider-unsupported");
  if (!input.sessionDir) return fallback("session-dir-missing");
  // 既に `--` があると、 足す引数の区切りがそのまま 2 つ目の位置引数になる。
  if (input.userArgs.includes("--")) return fallback("args-already-end-options");

  const source = readSource(sourcePath);
  if (!source.ok) return fallback(source.reason);

  const stagedPath = join(input.sessionDir, INITIAL_PROMPT_FILENAME);
  if (UNSAFE_ARGUMENT_CHARS.test(stagedPath)) return fallback("unsafe-session-path");
  try {
    writeFileSync(stagedPath, source.text, "utf8");
  } catch {
    return fallback("stage-failed");
  }
  return {
    kind: "argument",
    args: toArgs(`${INSTRUCTION_PREFIX}${stagedPath}`),
    text: source.text,
    stagedPath,
  };
}
