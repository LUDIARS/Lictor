---
title: Concordia への中継とフックの受け口の API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# Concordia への中継とフックの受け口の API

中の AI とフックが、セッションの身元を自分で付けずに Concordia を使うための口である。`session_id` は sidecar が付け、
要求の値で上書きさせない。待ち受け、認証、大きさの上限、共通の error は [sidecar の共通の契約](sidecar-http-api.md) に従う。
版は 1 で、項目の追加は互換とする。

相手の口が受け付けた時点で返る単発のものは、この口も単発とする。相手への要求の期限は 2 秒 (`relay.collaboration.*` は 1 回 2 秒、
`hook.file.send` は 8 秒) とし、期限を過ぎたら結果は不明として答え、自動では送り直さない。

中継の口に共通の error は次のとおり。各節には、これに足す分だけを書く。

| HTTP | `error` | 条件 | 再試行 | 復旧 |
|---|---|---|---|---|
| 503 | 登録が無い文 | Concordia に登録していない | 不可 | 中継を使わない |
| 相手の 4xx | 相手の `error` の語 | 相手が断った | 不可 | 要求を直す |
| 502 | `concordia_unavailable` | つながらない。要求は届いていない | 可 | 間を空けて送り直す |
| 502 | `concordia_outcome_unknown` | 送った後に切れた、期限を過ぎた | 不可 | 相手の側で確かめてから決める |

現物との差 (2026-12-25、19856b0):

- `relay.chat.send`、`relay.report.append`、`relay.event.send`、`relay.conflict.read` は、相手への要求に期限が無く、既定の 10 分まで待つ。
- 相手の 4xx と切断を、どちらも 500 にする。上の表の 502 の二つの語は、まだ無い。
- C++ 版の Concordia には、ここで中継する口の多くが無い。[Concordia クライアント契約](concordia-client.md#c-版の-concordia-との突き合わせ)を見る。

## relay.chat.send

| 項目 | 内容 |
|---|---|
| 目的 | セッションの発言を Concordia の channel へ出す |
| 口 | `POST /v1/chat` |
| 副作用 | Concordia の投稿。channel によっては Discord へも出る |
| `waitMs` | 3000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `channel` | 文字列 | 必須 | Concordia の channel の名前 |
| `text` | 文字列 | 必須 | - |
| `author_label` | 文字列 | 任意 | 省くと「役割 / 表示名」 |
| `in_reply_to` | 整数 | 任意 | 返信する投稿の id |
| `scope` | 文字列 | 任意 | - |
| `attachment_paths` | 文字列の配列 | 任意 | 同じ PC の絶対パス |

応答は Concordia の応答をそのまま返す。`session_id` と Discord の channel の id は sidecar が付ける。

現物との差: `attachment_paths` に文字列でない値が混じると、断らずに添付なしで投稿する。

| 入力・状況 | 期待結果 |
|---|---|
| `text` が無い | 400。投稿されない |
| 要求に別の `session_id` を入れる | 自分のセッションの id で投稿される |
| 相手が 2 秒答えない | 502 `concordia_outcome_unknown`。二度目は送らない |

## relay.report.append

| 項目 | 内容 |
|---|---|
| 目的 | ある日報に独白を足す。完了の報告には使わない |
| 口 | `POST /v1/report` |
| 副作用 | Concordia の日報の追記 |
| `waitMs` | 3000 |

要求は `monologue` (文字列、必須、空は不可) と `role` (文字列、任意)。応答は Concordia の応答。
相手が 404 で、本文の `error` が `report_not_found` のときだけ、404 `{"error":"report_not_found"}` を返す。相手の本文、URL、識別子は
含めない。日報の自動作成、送り直し、chat への転送はしない。

| 入力・状況 | 期待結果 |
|---|---|
| 日報がまだ無い | 404 `report_not_found` |

## relay.event.send

| 項目 | 内容 |
|---|---|
| 目的 | セッションの出来事を Concordia の履歴に残す |
| 口 | `POST /v1/event` |
| 副作用 | Concordia のイベントの行 |
| `waitMs` | 3000 |

要求は `kind` (文字列、必須)、`payload` (JSON、任意)、`ts` (epoch ミリ秒、任意)。応答は Concordia の応答。

| 入力・状況 | 期待結果 |
|---|---|
| `kind` が無い | 400 |

## relay.conflict.read

| 項目 | 内容 |
|---|---|
| 目的 | 同じ repo と枝を触っているほかのセッションを調べる |
| 口 | `GET /v1/conflicts?repo=&branch=` |
| 副作用 | なし |
| `waitMs` | 3000 |

`repo` を省くとセッションの作業フォルダ。自分のセッションは結果から外す。応答は Concordia の `GET /v1/monitor/conflicts` の応答。

| 入力・状況 | 期待結果 |
|---|---|
| ほかに誰も触っていない | 200。競合は空 |

## relay.collaboration.read

| 項目 | 内容 |
|---|---|
| 目的 | 委託の親子でつながる相手と、未回答の質問を見る |
| 口 | `GET /v1/collaboration` |
| 副作用 | なし |
| `waitMs` | 1000。手元の写しを返す |

応答は `connected`、`synchronized`、`error`、`truncated`、`links` (相手ごとの行)。連携が無ければ 503 `collaboration_unavailable`。
詳しい動きは [セッションの協働](../feature/session-collaboration.md)。

| 入力・状況 | 期待結果 |
|---|---|
| 接続が切れている | 200。`connected` は `false`。前の `links` は残る |

## relay.collaboration.send

| 項目 | 内容 |
|---|---|
| 目的 | つながる相手のセッションへ文を送る |
| 口 | `POST /v1/collaboration/message` |
| 副作用 | 相手の端末への入力 |
| `waitMs` | 5000。所属を確かめてから送るので、Concordia を 2 回呼ぶ |

要求は `run_id` (1〜128 文字) と `text` (1〜16000 文字)。知らない項目は断る。応答は
`{"accepted":true,"delivery":"unconfirmed"}`。相手の端末に入ったかは分からない。

| HTTP | `error` | 条件 | 再試行 |
|---|---|---|---|
| 400 | `invalid_body`、`invalid_collaboration_request`、`empty_collaboration_text` | 要求が合わない | 不可 |
| 403 | `collaboration_unrelated_run` | 自分とつながる委託でない | 不可 |
| 409 | `collaboration_peer_not_claimed`、`collaboration_run_not_active` | 相手がまだいない、終わっている | 不可 |
| 502 | `collaboration_unavailable` | 確かめる段で届かない。送っていない | 可 |
| 502 | `collaboration_send_outcome_unknown_do_not_resend`、`collaboration_outcome_unknown` | 送った後が分からない | 不可 |

現物との差: Concordia への 1 回の待ちが 8 秒なので、最長 16 秒かかる。

| 入力・状況 | 期待結果 |
|---|---|
| 知らない項目を含む | 400。送らない |
| 送った後に切れる | 502。自動では送り直さない |

## relay.collaboration.answer

| 項目 | 内容 |
|---|---|
| 目的 | 委託した側が、子の質問に答える |
| 口 | `POST /v1/collaboration/answer` |
| 副作用 | 子の質問の解決 |
| `waitMs` | 5000 |

要求は `run_id`、`question_id` (1 以上の整数)、`text` か `answer_index` (0 以上の整数) のどちらか一方。応答と error は
`relay.collaboration.send` と同じで、403 `collaboration_not_parent` (自分が親でない) を足す。

| 入力・状況 | 期待結果 |
|---|---|
| `text` と `answer_index` の両方 | 400 |
| 子の側から答える | 403 `collaboration_not_parent` |

## relay.taskflow-task.create

| 項目 | 内容 |
|---|---|
| 目的 | セッションの秘密を AI に見せずに、Concordia にタスクを作る |
| 口 | `POST /v1/taskflow/tasks` |
| 認証と認可 | sidecar が `x-concordia-session-id` と `x-concordia-session-secret` を添える |
| 副作用 | Concordia のタスク |
| `waitMs` | 3000 |

要求は JSON の object。`session_id` は sidecar が上書きする。相手の status と本文をそのまま返す。object でなければ 400、
中継に失敗したら 502 `concordia_proxy_failed`。

現物との差: C++ 版には PR #9 で入る。main の C++ 版 (19856b0) にはまだ無く、404 になる。

| 入力・状況 | 期待結果 |
|---|---|
| 要求に別の `session_id` を入れる | 自分の id に置き換わる |
| 相手が 403 を返す | 403。応答に秘密は入らない |

## relay.delegation.invoke

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 中の AI が、別のセッションへ仕事を委託する |
| 口 | `POST /v1/delegation/invoke` |
| 認証と認可 | `relay.taskflow-task.create` と同じ |
| 副作用 | 新しいセッションの起動と、その作業 |
| `waitMs` | 1000 |
| `timeoutMs` | 14760000。[`session.launch.run`](session-launch.md#sessionlaunchrun) の期限と同じ |
| `retainMs` | 3600000 |
| `durable` | `true`。台帳 (委託の記録) を持つ側が残す |
| `cancel` | `cooperative` |
| 同時に進める数 | 親のセッションごとに、台帳の側の上限。超えたら `CHAIN_BUSY` |

起動の持ち主は、2026-12-22〜23 の決定で Concordia から Nexus へ移る
(Concordia の `spec/plan/2026-12-22-lictor-execution-side.md`)。この口は、移した後も中の AI から見た形を変えない。

### 要求

JSON の object。項目は委託の雛形の契約 (Concordia) に従い、`parent_session_id` は sidecar が上書きする。

### チェーンの形

```text
delegation-invoke
├─ admission                    台帳で受け付け、起動してよいかを決める
└─ launch     after admission   Nexus がセッションを起動し、結果まで進める
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `admission` | - | 必須 | `runId:Id` | `launch-refused` (再試行不可)、`approval-required` (再試行不可。人が決める) | 委託の台帳を持つサービス (移行の間は `concordia`、後は `nexus`) | 0.2 秒、上限 10 秒 |
| `launch` | `admission` | 必須 | `sessionId:Id, outcome:文字列, summary:文字列` | `child-failed` | `nexus` のセッションの起動。その下に [`session.launch.run`](session-launch.md#sessionlaunchrun) が入る | 数分〜数時間、上限 4 時間 5 分 |

- 深さは 5 まで (この下に Nexus の根、Lictor の根、その段)。単位の数は 16 以下。
- `admission` が返る前に中の AI は待たなくてよい。途中の結果は、相手がどこまで進んだかの表示にだけ使う。

### 応答とエラー

成功の `data` は `runId`、`sessionId`、`outcome`、`summary`。要求を断る code は、登録が無い (503)、object でない (400)、
台帳の側の code (そのまま渡す) とする。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 受け付けて、起動に 20 秒かかる | 1 秒で `pending`。`admission` の `runId` が入っている。残りは push |
| 起動してよくない | `admission` は `failed` (`launch-refused`)、`launch` は `skipped` |
| 起動の後で子が落ちる | `launch` は `failed`。どの段かは `trace` で分かる |
| 同じ委託を二度送る | 同じチェーンとして扱い、二つ目のセッションを起動しない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | Concordia の応答をそのまま返す。受け付けたことだけが分かり、終わりは `delegation.run_changed` の知らせで届く |
| 今の相手 | 中の AI |
| 変わること | 起動の失敗と結果が、委託した側へ同じ形で返る |
| 並べて動かす間 | 起動の持ち主が Nexus へ移るまで今の口を残す |

## relay.cloud-work.run

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 中の AI が、クラウドのセッションへ仕事を投入する |
| 口 | `POST /v1/cloud-work/runs` |
| 認証と認可 | `relay.taskflow-task.create` と同じ |
| 副作用 | クラウドのセッションの起動 |
| `waitMs` | 1000 |
| `timeoutMs` | 300000。投入が受け付けられるまで。仕事の終わりは待たない |
| `retainMs` | 3600000 |
| `durable` | `true` |
| `cancel` | `none`。起動した後は止められない |
| 同時に進める数 | 相手の上限 |

### 要求とチェーンの形

要求は JSON の object で、`session_id` は sidecar が上書きする。

```text
cloud-work-run
├─ record                  投入の記録を作る
└─ start    after record   クラウドの側へ渡す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `record` | - | 必須 | `runId:Id` | `refused` (再試行不可) | `concordia` | 0.1 秒、上限 5 秒 |
| `start` | `record` | 必須 | `sessionRef:文字列` | `cloud-unavailable` (再試行可)、`start-unknown` (再試行不可。`effect` は `unknown`) | `concordia` | 10 秒、上限 280 秒 |

深さは 2、単位の数は 3。

### 応答とエラー、受け入れケース

成功の `data` は `runId` と `sessionRef`。

| 入力・状況 | 期待結果 |
|---|---|
| 1 秒以内に渡し終える | `succeeded` |
| 渡すのに 30 秒かかる | 1 秒で `pending`。`runId` が入っている |
| 渡した後の答えが無い | `start` は `failed` (`start-unknown`)。自動では投入し直さない |

### 切り替え

今の口は Concordia の応答をそのまま返す。C++ 版の Concordia には、この口がまだ無い。

## hook.permission.observe

| 項目 | 内容 |
|---|---|
| 目的 | 道具を使う前のフックが、何を使おうとしたかを控える。許可の判断はしない |
| 口 | `POST /v1/internal/permission-check` |
| 副作用 | 手元の控え (2 分で消える) と許可の記録 |
| `waitMs` | 1000。フックの待ちは 3 秒 |

要求は `tool_name` (必須)、`tool_input`、`permission_mode`。応答は、どの場合も `{"deferred":true,"reason":"…"}` とし、許可も拒否も返さない。
ここで判断すると、設定が許すものまでカードになるためである。

| 入力・状況 | 期待結果 |
|---|---|
| どの `permission_mode` でも | 200 `deferred:true` |

## hook.notification.post

| 項目 | 内容 |
|---|---|
| 目的 | CLI が人の許可を待っていることを、Concordia のカードにする |
| 口 | `POST /v1/internal/notification` |
| 副作用 | Concordia の許可のカード (許可を待つ文のときだけ) |
| `waitMs` | 1000。フックの待ちは 3 秒なので、カードは答えた後に裏で出す |

要求は `message` (文字列)、`cwd`、`claude_session_id`。応答は `{"ok":true,"kind":"permission"|"unknown"|…,"matched":真偽,"posted":真偽,"request_id":文字列か null}`。
`posted` は、出すことに決めたかを表す。出し損ねは許可の記録に残す。

現物との差: カードを出し終わるまで答えず、Concordia への要求に期限が無い。3 秒を超えるとフックは先に終わり、処理の枠だけが残る。

| 入力・状況 | 期待結果 |
|---|---|
| 許可を待つ文 | 200。`kind` は `permission` |
| 知らない文 | 200。カードは出さず、記録に残す |
| Concordia が答えない | 1 秒以内に 200。カードは出ない |

## hook.question.post

| 項目 | 内容 |
|---|---|
| 目的 | CLI が選択の画面を開く前に、質問を Concordia へ出す |
| 口 | `POST /v1/internal/ask-question` |
| 副作用 | Concordia の質問のカード |
| `waitMs` | 3000。フックの待ちは 4 秒。質問ごとの投稿は 2 秒を上限に並べて出す |

要求は `questions` (配列)。応答は `{"ok":true,"count":整数,"registered":整数,"ask_user_question_disabled":真偽}`。
`ask_user_question_disabled` が `true` のとき、フックは画面を開かせない。一つも出せなければ `false` を返し、画面を開かせる。
登録が無ければ `{"ok":true,"skipped":"no concordia"}`。

| 入力・状況 | 期待結果 |
|---|---|
| 画面を開かせない設定で、全部の投稿が失敗 | 200。`ask_user_question_disabled` は `false` |
| 3 つの質問 | 3 つを並べて出し、2 秒ほどで答える |

## hook.file.send

| 項目 | 内容 |
|---|---|
| 目的 | AI が人へ渡したファイルを、Concordia の投稿の添付にする |
| 口 | `POST /v1/internal/send-file` |
| 副作用 | Concordia の投稿 1 件 |
| `waitMs` | 10000。フックの待ちは 15 秒。投稿は 8 秒を上限にする |

要求は `files` (絶対パスの配列、1 件以上) と `caption`。応答は `{"ok":true,"relayed":件数,"message":…}`。
添付を断られたときだけ、パスを伏せた文だけの投稿を 1 回出し、502 `{"ok":false,"error":"…"}` を返す。結果が分からないときは、
文だけの投稿も出さない。

現物との差: 投稿に期限が無い。結果が分からないとき (切断、期限切れ) にも文だけの投稿を出すので、同じ知らせが二つ並びうる。

| 入力・状況 | 期待結果 |
|---|---|
| `files` が空 | 400 |
| 添付が大きすぎて断られる | 502。文だけの投稿が 1 件 |
| 投稿の後に切れる | 502。二つ目の投稿は出ない |
