/**
 * 起動直後の inject 保留ゲート.
 *
 * Concordia は子セッションの登録 (POST /v1/sessions) 直後に最初の依頼文を inject する
 * ことがある。 その時点で wrapped CLI の TUI がまだ入力を受け付けていないと、 書いた
 * 本文と Enter は消え、 transcript にも何も残らない (2026-11-30 lictor-8df01013:
 * 画面は 0 tokens・入力欄は空。 前任は起動時の "New MCP server found" 確認画面に
 * 本文を吸われた)。
 *
 * このゲートは「TUI の起動が済んだ」 と判断できるまで inject を保留し、 準備完了後に
 * settleMs 待ってから順に流す。 準備完了の判定:
 *   - 最初の pty 出力を見た (TUI プロセスが描画を始めた)
 *   - かつ isBooted() が true (claude は SessionStart hook が今回の起動で書いた
 *     transcript state ファイル。 それ以外の provider は常に true)
 *   - 確認画面を検出した場合は、 その後に通常入力欄が描画された
 * 長く保留が続いたら onLongHold で 1 回だけ知らせる (起動時の確認画面で止まって
 * いる可能性。 確認画面は人間の判断対象なので自動では答えない)。
 */

import { statSync } from "node:fs";
import { contract } from './contracts/contract-runtime.js'; /* augur-inject:import:b44dfb97 */
import augurContract_57e8bf0e from './contracts/startup-dialog.contract.js'; /* augur-inject:contract-predicate:6e47b73d */

/** 保留できる inject の上限。 超えた分は古いものから捨てて知らせる。 */
const MAX_HELD = 20;

/** 確認画面検出のために保持する直近出力の上限。 */
const OUTPUT_TAIL_CHARS = 32_768;

export interface StartupInjectGateOptions {
  /** 保留を解いた inject を実際に流す。 */
  deliver: (text: string, source: string | null | undefined) => void;
  /** TUI の起動が済んだか (poll される)。 */
  isBooted: () => boolean;
  /** 準備完了から flush までの待ち (ms)。 */
  settleMs: number;
  /** isBooted の poll 間隔 (ms)。 */
  pollMs?: number;
  /** この時間を超えて保留が続いたら onLongHold を 1 回呼ぶ (ms)。 0 以下で無効。 */
  longHoldMs?: number;
  /** provider 名 (確認画面の文言照合に使う)。 */
  providerName: string;
  onLongHold?: (info: { held: number; waitedMs: number; dialog: string | null }) => void;
  /** inject を流せずに捨てるたびに呼ぶ。 */
  onDrop?: (info: StartupInjectDrop) => void;
  log?: (msg: string) => void;
  now?: () => number;
}

export interface StartupInjectDrop {
  reason: "hold_queue_full" | "session_ending" | "delivery_failed";
  source: string | null | undefined;
  chars: number;
}

export interface StartupInjectGate {
  /** inject を受け取る。 準備完了後なら即 deliver、 前なら保留。 */
  submit: (text: string, source: string | null | undefined) => void;
  /** pty 出力を観測する (最初の出力 + 確認画面の検出)。 */
  noteOutput: (data: string) => void;
  /** 保留を解いて流し始めたか。 */
  isOpen: () => boolean;
  /** タイマーを止め、 保留分を捨てて知らせる。 */
  stop: () => void;
}

/** 端末出力から描画命令と制御文字を除いて照合用の平文にする。 */
export function plainTerminalText(output: string): string {
  return output
    // eslint-disable-next-line no-control-regex -- terminal escape sequence を意図的に対象にする
    .replace(/\x1b\][^\x07]*(?:\x07|\x1b\\)/gu, "")
    // eslint-disable-next-line no-control-regex -- CSI を空白へ (カーソル移動が語の区切りを兼ねる)
    .replace(/\x1b\[[0-?]*[ -/]*[@-~]/gu, " ")
    // eslint-disable-next-line no-control-regex -- 残った C0 制御文字を空白へ畳む
    .replace(/[\x00-\x1f\x7f]+/gu, " ")
    .replace(/\s+/gu, " ");
}

/**
 * 起動時の確認画面の状態を直近の出力から更新する。 出力末尾の切り詰めで確認画面の
 * 文言が消えても、 通常入力欄の表示を確認するまでは保留を解かない。
 */
export function detectStartupDialog(
  providerName: string,
  output: string,
  previous: string | null = null,
): string | null {
  if (providerName !== "claude") return null;
  return resolveStartupDialog(plainTerminalText(output), previous);
}

/** @implements SPEC-SESSION-EVENT-HOLD */
export function resolveStartupDialog(plain: string, previous: string | null): string | null {
  const mcp = plain.lastIndexOf("New MCP server found in");
  const trustOption = plain.lastIndexOf("Yes, I trust this folder");
  const trust = trustOption >= 0 && plain.lastIndexOf("Quick safety check:", trustOption) >= 0
    ? trustOption
    : -1;
  const composer = Math.max(
    plain.lastIndexOf("? for shortcuts"),
    plain.lastIndexOf("(shift+tab to cycle)"),
  );
  if (composer > Math.max(mcp, trust)) return null;
  if (mcp > trust) return "mcp-server-approval";
  if (trust >= 0) return "workspace-trust";
  return previous;
}
// @ts-expect-error augur-inject
resolveStartupDialog = contract(resolveStartupDialog, { ...augurContract_57e8bf0e, contractId: 'C-20', mode: 'observe', sample: 1, where: 'src/startup-inject-gate.ts:91', rule: 'contract-wrap', id: '57e8bf0e' }); /* augur-inject:contract-wrap:57e8bf0e */

/**
 * claude の起動判定: SessionStart hook (`lictor cli session-id-hook`) が今回の起動で
 * transcript state ファイルを書いたか。 同じ Lictor session id の前回起動が残した
 * 古いファイルを拾わないよう、 mtime が sinceMs (pty spawn 時刻) 以降のものだけを数える
 * (ファイル時刻の丸めを見込んで 1 秒の余裕を持たせる)。
 */
export function sessionStartObservedSince(statePath: string, sinceMs: number): boolean {
  try {
    const st = statSync(statePath, { throwIfNoEntry: false });
    return st !== undefined && st.size > 0 && st.mtimeMs >= sinceMs - 1000;
  } catch {
    return false;
  }
}

/**
 * 質問への回答のうち TUI の準備前に届いたものを、 inject と同じ保留へ載せる。 載せたら
 * true。 picker / ask マーカーの質問は transcript が出てから登録されるので
 * (`isTuiQuestion`)、 ここでは扱わず呼び出し側の回答経路に任せる。
 */
export function holdAnswerUntilReady(
  gate: Pick<StartupInjectGate, "isOpen" | "submit">,
  answer: { text: string; isTuiQuestion: boolean },
): boolean {
  if (gate.isOpen() || answer.isTuiQuestion) return false;
  gate.submit(answer.text, "concordia-question-answer");
  return true;
}

export function createStartupInjectGate(opts: StartupInjectGateOptions): StartupInjectGate {
  const now = opts.now ?? Date.now;
  const pollMs = opts.pollMs && opts.pollMs > 0 ? opts.pollMs : 250;
  const longHoldMs = opts.longHoldMs ?? 0;
  const held: Array<{ text: string; source: string | null | undefined }> = [];
  let sawOutput = false;
  let open = false;
  let stopped = false;
  let firstHeldAt: number | null = null;
  let longHoldReported = false;
  let outputTail = "";
  let startupDialog: string | null = null;
  let pollTimer: NodeJS.Timeout | null = null;
  let settleTimer: NodeJS.Timeout | null = null;

  const drop = (
    reason: StartupInjectDrop["reason"],
    item: { text: string; source: string | null | undefined },
  ): void => {
    opts.log?.(`startup inject gate: dropped inject (reason=${reason})`);
    try {
      opts.onDrop?.({ reason, source: item.source, chars: item.text.length });
    } catch {
      /* 通知は best-effort。 */
    }
  };

  const flush = (): void => {
    settleTimer = null;
    if (stopped) return;
    open = true;
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = null;
    }
    const items = held.splice(0, held.length);
    if (items.length > 0) {
      opts.log?.(`startup inject gate: TUI ready; releasing ${items.length} held inject(s)`);
    }
    for (const item of items) {
      try {
        opts.deliver(item.text, item.source);
      } catch (error) {
        opts.log?.(`startup inject gate: deliver failed: ${(error as Error).message}`);
        drop("delivery_failed", item);
      }
    }
  };

  const check = (): void => {
    if (stopped || open || settleTimer) return;
    if (firstHeldAt !== null && !longHoldReported && longHoldMs > 0
      && now() - firstHeldAt >= longHoldMs) {
      longHoldReported = true;
      const info = {
        held: held.length,
        waitedMs: now() - firstHeldAt,
        dialog: startupDialog,
      };
      opts.log?.(
        `startup inject gate: ${info.held} inject(s) held ${info.waitedMs}ms; TUI not ready`
        + (info.dialog ? ` (startup dialog: ${info.dialog})` : ""),
      );
      try {
        opts.onLongHold?.(info);
      } catch {
        /* 通知は best-effort。 */
      }
    }
    if (startupDialog !== null || !sawOutput) return;
    let booted = false;
    try {
      booted = opts.isBooted();
    } catch {
      booted = false;
    }
    if (!booted) return;
    settleTimer = setTimeout(flush, Math.max(0, opts.settleMs));
    settleTimer.unref?.();
  };

  pollTimer = setInterval(check, pollMs);
  pollTimer.unref?.();

  return {
    submit: (text, source) => {
      if (stopped) {
        drop("session_ending", { text, source });
        return;
      }
      if (open) {
        opts.deliver(text, source);
        return;
      }
      if (held.length >= MAX_HELD) {
        const oldest = held.shift();
        if (oldest) drop("hold_queue_full", oldest);
      }
      held.push({ text, source });
      if (firstHeldAt === null) firstHeldAt = now();
      opts.log?.(
        `startup inject gate: holding inject until TUI is ready (held=${held.length})`,
      );
    },
    noteOutput: (data) => {
      if (open || stopped) return;
      sawOutput = true;
      if (opts.providerName !== "claude") return;
      outputTail = (outputTail + data).slice(-OUTPUT_TAIL_CHARS);
      startupDialog = detectStartupDialog(opts.providerName, outputTail, startupDialog);
      if (startupDialog !== null && settleTimer) {
        clearTimeout(settleTimer);
        settleTimer = null;
      }
    },
    isOpen: () => open,
    stop: () => {
      stopped = true;
      for (const item of held.splice(0, held.length)) drop("session_ending", item);
      if (pollTimer) clearInterval(pollTimer);
      if (settleTimer) clearTimeout(settleTimer);
      pollTimer = null;
      settleTimer = null;
    },
  };
}
