# Concordia inject が送信されずセッションが無反応になる

- Status: mitigated (TUI 側の根本原因は未特定)
- Detected: 2026-11-30
- Actio task: `actio:8d823327-17b8-4904-bfaf-a6c65effd56a`

## Symptom

1. idle compaction 後の取りこぼし: `lictor-b16d1078` は 13:22 JST の Claude Code idle
   compaction ("Compacted while idle") 以降、 Cc の inject 2 件 (13:47 / 16:44、各 1 行) が
   transcript に user 発言として現れなかった。 Cc 側は inject 200・session_events 記録・WS 接続あり。
   別セッションでは idle compaction 後に入力欄へ `[Pasted text #7 +7 lines]` が残り、
   `submit watchdog: no user frame 2000ms after inject; forcing Enter` が出続けても送信されなかった
   (灰色の prompt suggestion も表示中)。 idle compaction 後に届いたセッションもある。
2. 起動直後の取りこぼし: 子セッションの登録直後に Cc が inject した最初の依頼文が、 TUI が入力を
   受け付ける前だったため消えた (0 tokens・入力欄は空・transcript 未作成。 2 回目で届いた)。
   別の子セッションは起動時の "New MCP server found in this project: excubitor" 確認画面に依頼文を
   吸われ、 約 2 時間止まった。

## Evidence

- `lictor-b16d1078` の transcript (`E--Document-Ars-Concordia--wt-stall-stack-watchdog/d4dd4ad6-....jsonl`)
  は compaction 後も同じファイルで、 04:22:13Z の `compact_boundary` / informational 以降に
  user 行も `queue-operation` も無い。 transcript の束縛ずれ (別ファイルへの移動) ではない。
- compaction 前の最後の assistant 発言に ask マーカーは無く、 Lictor の自動 inject 保留
  (pending-question-gate) が効く状態ではなかった。
- 旧 submit watchdog は user フレームが出るまで 2000ms ごとに `\r` を無期限に送り、 打ち切りも
  外部への通知も無かった。 Lictor の stderr は保存されないため、 当時 Lictor が書き込んだか・
  Enter を何回補ったかは事後に確認できない。

## Cause

- 起動直後: Lictor は Concordia の inject を TUI の準備を確かめずに即座に pty へ書いていた
  (`wrap.ts` の `onInject`)。 TUI 起動前や確認画面表示中の入力は失われる。
- 送信されない件: Enter (`\r`) を Claude Code が submit として扱わなかった。 なぜ扱わなかったか
  (idle compaction 後の入力欄の状態など) は Claude Code 内部の挙動で、 transcript と Lictor の
  コードからは特定できなかった。 Lictor 側の問題は、 押し続けるだけで上限も通知も無く、
  Cc からは「届けたのに何も起きない」 としか見えなかったこと。

## Resolution

- `src/submit-watchdog.ts`: 押し直しに上限 (`LICTOR_SUBMIT_WATCHDOG_MAX_RETRIES`、 既定 5) を設け、
  上限で打ち切ったら `lictor.inject.unsubmitted` を Concordia の session event に記録する
  (Concordia 不通時はログのみ)。
- `src/startup-inject-gate.ts`: 最初の pty 出力と、 claude では SessionStart hook が今回の起動で
  書いた transcript state を確かめるまで inject を保留し、 settle 後に流す。 長く保留したら
  `lictor.inject.held_startup` を 1 回記録する (確認画面の種別を添える。 自動では答えない)。

## Open questions

- idle compaction 後に Enter が効かない Claude Code 側の条件。 次回は
  `lictor.inject.unsubmitted` の記録時刻と画面を突き合わせて調べる。
- SessionStart hook が MCP 承認画面より前に発火するかは未実測。 前に発火する場合、 承認画面中の
  inject は settle 後にやはり画面へ流れる (そのときは held_startup の記録で気付ける保証も無い)。

## Regression guard

`tests/submit-watchdog.test.ts` (上限・打ち切り通知) と `tests/startup-inject-gate.test.ts`
(保留・解放・長時間保留の通知・確認画面の検出・state ファイルの鮮度判定)。
