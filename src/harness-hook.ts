// Lictor が spawn する Claude セッションへ渡す hook 設定の組み立て。
//
// 既定の 2 フック (permission-hook / ask-question-hook) に加え、ワークスペース直下の
// AIFormat harness-guard.mjs を PreToolUse(Bash) として注入する。これにより委託先
// 含む全セッションで「着手前に既知の地雷を止める」ガード (HARNESS §4) が効く。
//
// フックの場所は env ではなく、セッション cwd から上位ディレクトリを辿って
// `.claude/hooks/harness-guard.mjs` を探して決定する (ワークスペース直下に在るため
// どのリポ配下からでも一意に解決できる)。見つからなければ注入しない。
//
// 純粋ロジックのみ (node-pty 等に依存しない) で、テスト可能に wrap.ts から分離。

import { existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { encodeSessionStateDirArgument } from "./session-state-authority.js";

export interface HookCommand {
  type: "command";
  command: string;
  timeout: number;
}
export interface HookMatcher {
  // SessionStart 等 matcher を取らない hook では省略する。
  matcher?: string;
  hooks: HookCommand[];
}
export interface LictorHookSettings {
  hooks: {
    PreToolUse: HookMatcher[];
    PostToolUse: HookMatcher[];
    SessionStart: HookMatcher[];
    Notification: HookMatcher[];
  };
}

/**
 * C++ 版 (`cpp/src/hooks.cpp`) へ移植済みで、 TS 版との差分テスト
 * (`cpp/tests/hook-parity.mjs`) を通っている hook。 増やすときは差分テストも足す。
 */
export const NATIVE_HOOKS: ReadonlySet<string> = new Set([
  "permission-hook",
  "ask-question-hook",
  "notification-hook",
  "send-file-hook",
  "session-id-hook",
]);

const GUARD_REL = join(".claude", "hooks", "harness-guard.mjs");

/**
 * セッション cwd から上位へ辿り `.claude/hooks/harness-guard.mjs` を探す。
 * 最初に見つかった絶対パスを返す。無ければ null (= 注入しない)。
 */
export function resolveHarnessGuard(cwd: string): string | null {
  let dir = cwd;
  while (dir) {
    const cand = join(dir, GUARD_REL);
    if (existsSync(cand)) return cand;
    const parent = dirname(dir);
    if (parent === dir) break; // ルート到達
    dir = parent;
  }
  return null;
}

/**
 * Claude へ `--settings` で渡す hook 設定オブジェクトを組み立てる。
 * harnessGuard が非 null のとき PreToolUse(Bash) に harness-guard を足す。
 */
export function buildLictorHookSettings(
  harnessGuard: string | null,
  sessionStateDir: string,
  // hook から Lictor 自身を呼ぶ前置き。 wrap.ts は実行中の node + bin の絶対パスを渡す
  // (PATH に lictor が無い拠点でも hook が動くように。 lictor-command.ts)。
  lictorCommand = "lictor",
  // C++ 版 (cpp/) の実行ファイルを指す前置き。 非 null のときだけ、 移植済みの
  // NATIVE_HOOKS を C++ 版で起動する (spec/plan/2026-12-13-cpp-migration.md Phase 1)。
  nativeHookCommand: string | null = null,
): LictorHookSettings {
  const cli = (args: string): string => {
    const name = args.split(" ", 1)[0];
    const prefix = nativeHookCommand && NATIVE_HOOKS.has(name) ? nativeHookCommand : lictorCommand;
    return `${prefix} cli ${args}`;
  };
  const preToolUse: HookMatcher[] = [
    {
      // 自動許可モードでは無害な読み取りを遅延通知できるよう、Read/Glob/Grep も含める。
      // 人による確認は最大 10 分待つため、hook 自体には終了処理用の余裕を加える。
      matcher: "Bash|Edit|Write|MultiEdit|NotebookEdit|Read|Glob|Grep|mcp__.*",
      hooks: [{ type: "command", command: cli("permission-hook"), timeout: 610 }],
    },
    {
      // AskUserQuestion を picker-open 時に検知して Concordia へ早期投稿する。
      matcher: "AskUserQuestion",
      hooks: [{ type: "command", command: cli("ask-question-hook"), timeout: 10 }],
    },
  ];

  if (harnessGuard) {
    // harness-guard は Bash のみを見て exit 2 で差し戻す (HARNESS §4 の地雷)。
    // パスは shell に渡るため forward-slash + quote に正規化する。
    const path = harnessGuard.replace(/\\/g, "/");
    preToolUse.push({
      matcher: "Bash",
      hooks: [{ type: "command", command: `node "${path}"`, timeout: 10 }],
    });
  }

  // PostToolUse: SendUserFile が成功した後に発火する。 SendUserFile はローカル
  // harness にファイルを渡すだけで Discord には何も届かないため、 ここで拾って
  // Concordia chat の添付として中継する (これが無いと 「送ったのに届かない」 が
  // 無言で起きる)。 ファイル読み込み + webhook 送出があるので余裕を持たせる。
  const postToolUse: HookMatcher[] = [
    {
      matcher: "SendUserFile",
      hooks: [{ type: "command", command: cli("send-file-hook"), timeout: 30 }],
    },
  ];

  // SessionStart: 起動 / `/clear` / resume / compact のたびに現 claude session_id と
  // 実 transcript_path を state ファイルへ記録する。 transcript-tail はこの transcript_path
  // を権威ソースに tail 対象を束縛し、 `/clear` 後の新 JSONL へも追従する (matcher 無しで
  // 全 source に効かせる)。
  const sessionStart: HookMatcher[] = [
    {
      hooks: [{
        type: "command",
        command: cli(`session-id-hook ${encodeSessionStateDirArgument(sessionStateDir)}`),
        timeout: 10,
      }],
    },
  ];

  // Notification: Claude が人間の入力待ちで止まったときだけ発火する。 許可カードの
  // 発火点はここ (PreToolUse だと全コマンドで出るため使えない)。 停止中の通知なので
  // タイムアウトは短くてよい。
  const notification: HookMatcher[] = [
    {
      hooks: [{ type: "command", command: cli("notification-hook"), timeout: 10 }],
    },
  ];

  return {
    hooks: {
      PreToolUse: preToolUse,
      PostToolUse: postToolUse,
      SessionStart: sessionStart,
      Notification: notification,
    },
  };
}
