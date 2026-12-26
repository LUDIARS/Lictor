/**
 * Watchdog for remote text injection. After provider.submitInject writes text
 * to the wrapped TUI, the injected text may remain in the input buffer without
 * being submitted. If transcript-tail does not observe a user frame in time,
 * the watchdog sends Enter and retries a bounded number of times.
 *
 * 押し直しには上限がある。 上限まで Enter を補っても user フレームが出ないときは
 * 押すのをやめ、 onGiveUp で「inject 未送信」 を呼び出し側へ知らせる。 無言で
 * Enter を押し続けると、 TUI が Enter を受け付けない状態 (入力欄に本文が残った
 * まま等) が Lictor の外から見えないため (2026-11-30 lictor-b16d1078 の事象)。
 */

/** 既定の押し直し上限。 2000ms 間隔なら約 10 秒で打ち切る。 */
export const DEFAULT_SUBMIT_WATCHDOG_MAX_RETRIES = 5;

/** arm 時に渡す、 打ち切り通知へ載せる inject の情報 (本文は持たない)。 */
export interface SubmitWatchdogArmInfo {
  /** inject の出所 (Concordia の source 等)。 */
  source?: string;
  /** 注入した本文の文字数。 */
  chars?: number;
}

/** 押し直し上限に達したときの通知内容。 */
export interface SubmitWatchdogGiveUp extends SubmitWatchdogArmInfo {
  /** 補った Enter の回数。 */
  retries: number;
  /** 最初の arm から打ち切りまでの経過 ms。 */
  waitedMs: number;
}

export interface SubmitWatchdog {
  /** Call immediately after submitInject. Re-arms the timer and resets the retry count. */
  arm: (info?: SubmitWatchdogArmInfo) => void;
  /** Call when transcript-tail observes the submitted user message. */
  noteUserMessage: () => void;
  /** Cleanup timer state on shutdown. */
  stop: () => void;
}

export interface SubmitWatchdogOptions {
  /** Enter sink, normally ctx.ptyWriter. */
  write: (data: string) => void;
  /** 真の間は Enter を押さずに待つ (許可の画面では Enter が答えになる)。 回数にも数えない。 */
  paused?: () => boolean;
  /** Retry interval. Disabled when <= 0. */
  timeoutMs: number;
  /**
   * 補う Enter の上限回数。 上限に達した後さらに timeoutMs 待っても user フレームが
   * 出なければ打ち切る。 0 以下・非数は既定値。
   */
  maxRetries?: number;
  /** 押し直し上限で打ち切ったときに 1 回だけ呼ぶ (次の arm まで再通知しない)。 */
  onGiveUp?: (info: SubmitWatchdogGiveUp) => void;
  /** Best-effort diagnostic log. */
  log?: (msg: string) => void;
  /** テスト用の時計。 */
  now?: () => number;
}

export function createSubmitWatchdog(opts: SubmitWatchdogOptions): SubmitWatchdog {
  const now = opts.now ?? Date.now;
  const maxRetries =
    Number.isInteger(opts.maxRetries) && (opts.maxRetries as number) > 0
      ? (opts.maxRetries as number)
      : DEFAULT_SUBMIT_WATCHDOG_MAX_RETRIES;
  let timer: NodeJS.Timeout | null = null;
  let armed = false;
  let retries = 0;
  let firstArmedAt = 0;
  let lastInfo: SubmitWatchdogArmInfo = {};

  const clear = (): void => {
    if (timer) {
      clearTimeout(timer);
      timer = null;
    }
  };

  const giveUp = (): void => {
    armed = false;
    const info: SubmitWatchdogGiveUp = {
      ...lastInfo,
      retries,
      waitedMs: Math.max(0, now() - firstArmedAt),
    };
    opts.log?.(
      `submit watchdog: no user frame after ${retries} forced Enter(s); giving up `
      + `(waited ${info.waitedMs}ms) — inject likely not submitted`,
    );
    try {
      opts.onGiveUp?.(info);
    } catch {
      /* 通知は best-effort。 */
    }
  };

  const schedule = (): void => {
    if (!armed || !(opts.timeoutMs > 0)) return;
    clear();
    timer = setTimeout(() => {
      timer = null;
      if (!armed) return;
      if (opts.paused?.()) {
        schedule();
        return;
      }
      if (retries >= maxRetries) {
        giveUp();
        return;
      }
      retries += 1;
      opts.log?.(
        `submit watchdog: no user frame ${opts.timeoutMs}ms after inject; forcing Enter `
        + `(${retries}/${maxRetries})`,
      );
      try {
        opts.write("\r");
      } catch {
        /* best-effort - pty may already be gone. */
      }
      schedule();
    }, opts.timeoutMs);
    timer.unref?.();
  };

  return {
    arm: (info) => {
      if (!(opts.timeoutMs > 0)) return;
      if (!armed) firstArmedAt = now();
      armed = true;
      retries = 0;
      lastInfo = info ?? {};
      schedule();
    },
    noteUserMessage: () => {
      armed = false;
      retries = 0;
      clear();
    },
    stop: () => {
      armed = false;
      clear();
    },
  };
}
