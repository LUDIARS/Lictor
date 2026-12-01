# 登録直後の inject が dispatch 接続前に捨てられる

- Status: fixed in source (build と実セッションでの確認は未実施)
- Detected: 2026-12-01
- Actio task: `actio:99c0e3f7-769b-494d-9879-0b5ccedac5c9` (不具合: `91cd06f8-8293-48af-b074-dc860afe45e7`)

## Symptom

repo-brief で立てたリポ担当 3 件で、最初の Cc Session policy と依頼文が届かず、担当は transcript
0 件のまま待機した。Concordia には登録の約 1 秒後に inject 2 件が記録されていたが、Lictor の
`lictor.inject.held_startup` / `lictor.inject.unsubmitted` は 1 件も無かった。

## Cause

Lictor は登録直後に受信処理の無い WebSocket を開き、準備が済んでから (今回は登録の 8〜9 秒後)
それを閉じて dispatch 付きの接続を開き直していた。Concordia は登録応答の 1.5 秒後に一度だけ
inject を流すため、受信処理の無い接続に届いて消えた。起動直後の保留ゲートより前なので、記録も
通知も残らなかった。準備が 1.5 秒を超えると起きる。

## Resolution

接続を 1 本にして張り替えをやめ、reactor の準備前に届いた配送イベントは保持して順に流す。
捨てる場合は `lictor.inject.dropped` を送る ([仕様](../../feature/session-event-hold.md))。

## Open questions

- Concordia の一度きりの送信 (受け取り確認・再送なし) は変えていない。接続成立前と再接続中の
  イベントは引き続き失われる。
- 実セッションでの再現確認はしていない。

## Regression guard

`tests/session-channel.test.ts`、`tests/session-event-relay.test.ts`、
`tests/startup-inject-gate.test.ts`、`tests/inject-report.test.ts`。
