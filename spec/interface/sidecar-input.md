---
title: 端末への入力の API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# 端末への入力の API

包んでいる CLI の端末へ、鍵の入力を代わりに送る口である。待ち受け、認証、大きさの上限、共通の error は
[sidecar の共通の契約](sidecar-http-api.md) に従う。版は 1 で、項目の追加は互換とする。

どの口も、答えは「端末へ書いた」までを意味し、CLI がそれを受け取って動いたことは意味しない。動いた結果は transcript で見る。
端末が無ければ、どれも 503 (`input.model-effort.send` だけは `pty_not_available`) で、何も書かない。

`input.slash.send`、`input.rename.send`、`input.model-effort.send` は、Claude が許可を聞いている間は 409
`permission_pending` で、何も書かない。許可が済んでから送り直してよい ([許可を待つ間の保留](../feature/permission-hold.md))。

## input.keys.send

| 項目 | 内容 |
|---|---|
| 目的 | 鍵の並びをそのまま送る |
| 口 | `POST /v1/keys` |
| 副作用 | 端末への入力 |
| `waitMs` | 1000 |

要求は `data` (文字列、必須)。制御文字は Tab、改行、復帰、BS、ESC だけを残して落とす (Ctrl-C も落ちる)。
応答は `{"ok":true,"sent_bytes":整数}`。落とした後が空なら 400。

| 入力・状況 | 期待結果 |
|---|---|
| `"ls\r"` | 200。`sent_bytes` は 3 |
| Ctrl-C だけ | 400。CLI は止まらない |

## input.answer.send

| 項目 | 内容 |
|---|---|
| 目的 | 選択の画面 (AskUserQuestion) で、番号の選択肢を選ぶ |
| 口 | `POST /v1/answer` |
| 副作用 | 端末への入力 (下矢印を `choice` - 1 回と Enter) |
| `waitMs` | 1000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `choice` | 整数 | 必須 | 1〜50 |
| `escape_first` | 真偽 | 任意 (`false`) | 先に ESC を送る |

応答は `{"ok":true,"choice":番号}`。値域に合わなければ 400。

| 入力・状況 | 期待結果 |
|---|---|
| `choice:3` | 200。下矢印 2 回と Enter |
| `choice:0`、`1.5` | 400。何も書かない |

## input.slash.send

| 項目 | 内容 |
|---|---|
| 目的 | CLI のスラッシュコマンドを打つ |
| 口 | `POST /v1/slash` |
| 副作用 | 端末への入力 |
| `waitMs` | 1000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `cmd` | 文字列 | 必須 | `^[a-z][a-z0-9-]{0,40}$`。先頭の `/` は除く |
| `args` | 文字列 | 任意 | 制御文字と先頭の `/` を除き、200 文字で切る |

応答は `{"ok":true,"sent":"/cmd args"}`。値域に合わなければ 400。

| 入力・状況 | 期待結果 |
|---|---|
| `cmd:"compact"` | 200。`/compact` と復帰 |
| `args` に改行を含む | 200。改行は落ち、二つ目のコマンドにならない |

## input.rename.send

| 項目 | 内容 |
|---|---|
| 目的 | CLI のセッションに名前を付ける |
| 口 | `POST /v1/rename` |
| 副作用 | 端末への入力 (`/rename <text>`) |
| `waitMs` | 1000 |

要求は `text` (文字列、必須)。整え方は `input.slash.send` の `args` と同じ。応答は `{"ok":true,"sent":"<text>"}`。
整えた後が空なら 400。

| 入力・状況 | 期待結果 |
|---|---|
| `"/a\rb"` | 200。`sent` は `ab` |

## input.model-effort.send

| 項目 | 内容 |
|---|---|
| 目的 | 動いている CLI のモデルと考える深さを切り替える |
| 口 | `POST /v1/runtime/model-effort` |
| 副作用 | 端末への入力 (`/model`、続けて `/effort`) |
| `waitMs` | 2000。二つの間を 200 ミリ秒空け、同じ端末への切り替えは一つずつ送る |
| 同時に進める数 | 端末ごとに 1。残りは待つ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `model` | 文字列 | 必須 | 1〜100 文字。英数字で始まる英数字と `._:-` |
| `effort` | 文字列 | 必須 | `low`、`medium`、`high`、`xhigh`、`max` |

応答は `{"ok":true,"message":"…"}`。`message` は、送ったことだけを伝える。

| HTTP | `error` | 条件 | 復旧 |
|---|---|---|---|
| 400 | `invalid_model`、`invalid_effort` | 値域に合わない | 要求を直す |
| 409 | `interactive_selection_required` | codex。`/model` が選択の画面なので遠隔で選べない | 人が選ぶか、その設定で起動し直す |
| 409 | `provider_runtime_switch_unsupported` | `claude` と `codex` のほか | 起動し直す |
| 503 | `pty_not_available` | 端末が無い | 使わない |

| 入力・状況 | 期待結果 |
|---|---|
| 二つの切り替えが同時に届く | 1 つ目の 2 行、2 つ目の 2 行の順に入り、混ざらない |
| codex のセッション | 409。何も書かない |

## input.permission.answer

| 項目 | 内容 |
|---|---|
| 目的 | 画面のカードで人が答えた許可を、開いている許可の画面へ伝える |
| 口 | `POST /v1/internal/permission-response` |
| 副作用 | 端末への入力 (決まった並びだけ)、許可の記録 |
| `waitMs` | 1000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `request_id` | 文字列 | 必須 | カードの id |
| `decision` | 文字列 | 必須 | `allow`、`deny`、`ask` |

応答は `{"ok":true,"via":"keystroke"}`。カードは出してから 10 分で失効する。`reason` を渡しても使わない。

| HTTP | 条件 | 復旧 |
|---|---|---|
| 400 | 値域に合わない | 要求を直す |
| 404 | 知らない `request_id`、失効した、答え済み | 端末で人が答える |
| 503 | 端末が無い | 同上 |

| 入力・状況 | 期待結果 |
|---|---|
| 出してから 11 分後の `allow` | 404。端末へは何も入らない |
| 同じ答えを二度送る | 二度目は 404 |
