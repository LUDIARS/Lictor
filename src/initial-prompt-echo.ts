/**
 * 起動引数で渡した依頼文を、 打鍵経路でもう一度流さないためのフィルタ.
 *
 * 呼び出し元 (Concordia) は引数で渡せたかを知らなくても、 同じ本文を従来どおり
 * inject してよい。 引数で渡せた起動に限り、 本文が一致する最初の 1 件をここで捨てる。
 * 2 件目以降は意図した再送とみなして通す (引数の依頼を担当が読めなかったときの復旧口)。
 *
 * @implements SPEC-INITIAL-PROMPT-ARG (spec/feature/initial-prompt-launch-arg.md)
 */

import { normalizePromptText } from "./initial-prompt.js";

export interface InitialPromptEchoFilter {
  /** 引数で渡した本文と同じか。 状態は変えない。 */
  isDelivered: (text: string) => boolean;
  /** inject を受け取り、 重複の最初の 1 件を除いて forward へ流す。 */
  submit: (text: string, source: string | null | undefined) => void;
}

export interface InitialPromptEchoFilterOptions {
  /** 起動引数で渡した本文。 渡していなければ null (全て素通し)。 */
  deliveredText: string | null;
  /** 打鍵経路の入口。 */
  forward: (text: string, source: string | null | undefined) => void;
  log?: (message: string) => void;
}

export function createInitialPromptEchoFilter(
  opts: InitialPromptEchoFilterOptions,
): InitialPromptEchoFilter {
  const delivered = opts.deliveredText === null ? "" : normalizePromptText(opts.deliveredText);
  let dropped = false;
  const isDelivered = (text: string): boolean =>
    delivered !== "" && normalizePromptText(text) === delivered;
  return {
    isDelivered,
    submit: (text, source) => {
      if (!dropped && isDelivered(text)) {
        dropped = true;
        opts.log?.("initial prompt: dropped an inject already passed as a launch argument");
        return;
      }
      opts.forward(text, source);
    },
  };
}
