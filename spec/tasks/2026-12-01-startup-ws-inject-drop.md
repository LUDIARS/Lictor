---
task: startup-ws-inject-drop
project: Lictor
kind: 実装
created: 2026-12-01
source_session: lictor-2234ab05-74cb-4220-941c-954ada7d8039
memory_links: []
---

# 起動直後の inject を dispatch 接続前に捨てないようにする

不具合 `actio:91cd06f8-8293-48af-b074-dc860afe45e7` の修正。Actio task は
`actio:99c0e3f7-769b-494d-9879-0b5ccedac5c9`。仕様は `spec/feature/session-event-hold.md`。

## 目的

Concordia が登録の約 1.5 秒後に一度だけ流す inject が、受信処理の無い WebSocket に届いて
記録も残らず消えるのを止める。

## 変更内容

- WebSocket は登録直後に開く 1 本だけにし、張り替えない。接続の成立は最大 1 秒待つ。
- reactor を差すまで、自セッション宛ての配送イベント (上限 50 件・120 秒) と `hello` を保持して順に流す。
- TUI の準備前に届いた質問回答は起動直後の保留に載せる。
- 配送を捨てるときは `lictor.inject.dropped` を送る (理由付き、本文なし)。

## 変更境界

- 変更は Lictor の受信側だけ。Concordia の送信 (一度きり・再送なし) と pty への打鍵方法は変えない。
- sidecar の HTTP API と環境変数は変えない。session event の種別が 1 つ増える。
- 接続成立前と再接続中に流れたイベントは引き続き受け取れない。

## 復旧方法

このコミットを revert して `npm run build` し、以後に起動するセッションから従来の動作へ戻る。
永続データと設定の移行は無い。起動中の wrapper は再起動するまで古いコードのまま。

## 検証

- `tsc --noEmit`: エラー無し。
- `npm test` (最終のソース): 734 件中 733 件通過、1 件 skip。
- 途中の 1 回の全体実行では 28 件が失敗した (sidecar 系を含む複数ファイルと、本変更の擬似サーバ試験
  2 件)。失敗の詳細は保存しておらず原因は未特定。直後の全体実行と、`session-channel` /
  `report-sidecar` の単独実行は全件通過した。追加の繰り返し実行は取り込み検査 hook に止められ未実施。
- 未実施: 実 claude を起動する確認、実 Concordia との接続確認、build と再起動。

## 受け入れ条件

- 登録から dispatch 接続までの間に届いた inject が順に deliver されることを node:test で固定する。
- 保持の上限・期限超過と pty 不在で捨てるとき、本文を含まない `lictor.inject.dropped` を送る。
- README と DESIGN.md が新しい接続と保持の動作を説明している。
