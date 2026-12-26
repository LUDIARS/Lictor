---
title: sidecar の共通の契約
type: interface
service: lictor
domain: session-coordination
status: draft
---

# sidecar HTTP API

sidecar のどの口にも効く決まりをまとめる。口の一覧は [API の一覧](README.md)、一つずつの定義は次に置く。

| 領域 | 文書 |
|---|---|
| セッションの状態、題、transcript、終了 | [sidecar-session.md](sidecar-session.md) |
| スキル、作業フォルダの読み取り | [sidecar-workspace.md](sidecar-workspace.md) |
| 端末への入力 | [sidecar-input.md](sidecar-input.md) |
| Concordia への中継、フックの受け口 | [sidecar-relay.md](sidecar-relay.md) |
| 実装の道具 (bind、サービス操作、審査、PR、worktree) | [sidecar-work.md](sidecar-work.md) |

## 待ち受け

- セッションごとに `127.0.0.1` の空きポートで待ち受ける。ほかの番地には bind しない。
- ポートは、子プロセスの環境変数 `LICTOR_PORT`、Concordia に登録した `metadata.lictor_port`、Remote Control に
  後付けしたときの登録ファイル (`<作業フォルダ>/.lictor/attached/<claude の session id>.json`) の三つで伝える。
- 版は `GET /v1/version` で返す Lictor の版に従う。項目の追加は互換とし、受け手は知らない項目を無視する。

## 認証と認可

- 接続元が loopback でなければ、どの口も 403 `{"error":"loopback only"}`。この確かめは、どの handler よりも先に行う。
- 同じ PC の利用者を信頼の境とする。口ごとの資格は無い。
- 中の AI には Concordia の秘密を見せない。秘密が要る中継 (`relay.delegation.invoke` など) では、sidecar が代わりに添える。

## 上限と待ち

| 対象 | 上限 | 超えたとき |
|---|---|---|
| 要求の本文 | 64 KiB | 400 `body too large` |
| 本文 (受け皿の Portus の上限) | 1 MiB | 413 |
| ヘッダー | 16 KiB | 431 |
| 要求を読み終えるまで | 30 秒 | 切断 |
| 同時に処理する要求 | 12 | 空くまで待つ。待ちが 1024 を超えたら 503 |
| そのうち、ほかのサービスや子プロセスを待つ要求 (`relay.*`、`work.*`、`session.task.write`、`hook.question.post`、`hook.file.send`) と、時間のかかる `workspace.file.search` | 8 | 503 `relay_busy`。何も送っていない |

- 本文は JSON。空の本文は `{}` と読む。JSON でなければ 400 `invalid JSON`。
- どの口も、`waitMs` を超えて処理の枠を占めない。ほかのサービスを待つ仕事はチェーンにし、`pending` で答えて枠を返す。
- 中継の口は、相手への要求に自分の期限を持つ。期限は「相手の `waitMs` に通信の分を足した長さ」以上で、自分の `waitMs` 以下とする。
- フックから呼ばれる口の答えは、フックの側の待ち (`hook.*` の各節) より先に返す。

## error の形

`{"error": "<文>"}`。値は、小文字と `_` の決まった語か、人が読む英文のどちらかである。呼び出し側が分岐に使ってよいのは、
各 API の節の表にある語だけとする。

| HTTP | `error` | 条件 | 再試行 | 復旧 |
|---|---|---|---|---|
| 400 | `body too large`、`invalid JSON`、項目ごとの文 | 要求が表に合わない | 不可 | 要求を直す |
| 403 | `loopback only` | 接続元が loopback でない | 不可 | 同じ PC から呼ぶ |
| 404 | `not found` | 知らない method と path の組 | 不可 | 一覧を確かめる |
| 500 | 内部の例外の文 | 思わぬ失敗 | 不可 | ログを見る |
| 403 | `origin_not_allowed`、`host_not_allowed` | 要求の出どころが、この PC のプログラムでない | 不可 | `127.0.0.1` か `localhost` へ、CLI やフックから呼ぶ |
| 503 | `relay_busy` | ほかのサービスを待つ要求が、もう 8 つある | 可 | 間を空けて送り直す |
| 503 | `sidecar closed` | 終了の途中 | 不可 | 終わったセッションとして扱う |
| 503 | `Concordia not registered for this session` | 登録が無い (単独で動いている) | 不可 | Concordia を使わずに続ける |
| 503 | `pty not available — sidecar not wrapping a claude session` | 端末を包んでいない | 不可 | 入力の口を使わない |

## チェーン

C++ 版は、時間のかかる仕事を、段の状態で返せる。対象は [`work.*`](sidecar-work.md) の 5 つと
[`session.shutdown.run`](sidecar-session.md#sessionshutdownrun)。封筒と段の意味は AIFormat の `protocol/stateful-process-chain.md`、
JSON の形と HTTP の対応は `protocol/chain-carriage.md` の「画面: HTTPS」に従う。

| 操作 | 口 |
|---|---|
| 始める | 今の口に、項目と並べて `ctx: { chain, call, unitLimit, waitMs }` を足す。`chain` は UUID、`call` は `"1"`、`unitLimit` は 256 |
| 続きを読む | `GET /api/chains/{chain}/{call}?afterSeq=<整数>`。その時の状態をすぐ返す。2 秒以上空けて繰り返す |
| 取り消す | `POST /api/chains/{chain}/{call}/cancel`。今はどの操作も `CHAIN_CANCEL_UNSUPPORTED` |

- `ctx` が無ければ、今までの口として動く。応答の形も待ち方も変わらない。
- `waitMs` までに終われば結果を、終わらなければ途中の段を `pending` で返す。仕事は続く。`waitMs` は 10 秒まで。
- 同じ `chain` で送り直しても、二度は動かない。内容が違えば `CHAIN_CONFLICT`。
- 操作の種類ごとに、同時に進めるのは 1 つ。超えたら 429 `CHAIN_BUSY`。
- error の形は `{"error":{"code","retryable","message"}}`。本文が JSON でないか大きすぎるときだけ、上の表の形になる。
- 持ち主は空とする。届くのは同じ PC の利用者だけで、互いのチェーンを読んでよい。
- 結果はメモリにだけ置く。セッションが終われば読めない。

## 共通の受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| loopback でない接続元 | 403。handler は動かない |
| 64 KiB を超える本文 | 400 `body too large`。状態は変わらない |
| 知らない path | 404 `not found` |
| Concordia に登録していないセッションで中継の口を呼ぶ | 503。例外の文や stack trace は出ない |
| Concordia が答えないまま、中継の要求が 8 つ重なる | `GET /api/health` が `waitMs` 以内に 200 を返す。9 つ目の中継は 503 `relay_busy` |

## 現物との差

2026-12-25、19856b0 をビルドし、偽の Concordia と偽の `claude` につないで確かめた分には「実測」と書く。

- 500 の `error` に、内部の例外の文がそのまま入る。

## セキュリティ不変条件

- 全エンドポイントは `127.0.0.1` バインド + ハンドラ先頭で loopback 検証。
- TUI へ書き込む系（rename/slash/runtime model-effort/keys/answer/permission-response）は
  注入前に必ずサニタイズ。許可回答は外部文字列を pty へ流さず、`permission_answer.cpp` の
  固定シーケンス（Enter / ESC）だけを使う
  （C0/DEL 除去・先頭 `/` 除去で slash チェイン防止・長さ cap）。詳細は
  [`../feature/keystroke-injection.md`](../feature/keystroke-injection.md)。
- Concordia 依存は best-effort（落ちても 503 で劣化、stack trace を出さない）。
