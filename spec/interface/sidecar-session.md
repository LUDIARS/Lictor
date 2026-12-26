---
title: セッションの状態、題、transcript、終了の API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# セッションの状態、題、transcript、終了の API

待ち受け、認証、大きさの上限、共通の error は [sidecar の共通の契約](sidecar-http-api.md) に従う。ここには API ごとの分だけを書く。
どの API も版は 1 で、項目の追加は互換とする。「使う相手」は [一覧](README.md) に書いた。

## health.read

| 項目 | 内容 |
|---|---|
| 目的 | この sidecar が動いているかと、Lictor の版を確かめる |
| 口 | `GET /api/health`。古い口の `GET /v1/health` (`health.legacy.read`) と、版だけの `GET /v1/version` (`version.read`) も残す |
| 副作用 | なし |
| `waitMs` | 1000。ほかの要求が待っている間も守る |

要求の項目は無い。応答は AIFormat の `RULE_SRE.md` §2 の形にする。

| 口 | 応答 (200) |
|---|---|
| `GET /api/health` | `{"ok":true,"service":"lictor","version":"<semver>"}` |
| `GET /v1/health` | `{"ok":true}` |
| `GET /v1/version` | `{"name":"lictor","version":"<semver>"}` |

`version` は Lictor 自身の版とする。親から受け継いだ `EXCUBITOR_SERVICE_VERSION` は親のサービスの版なので使わない。

| 入力・状況 | 期待結果 |
|---|---|
| 動いている sidecar | 200。上の形 |
| Concordia が落ちている | 200。Concordia の状態は `session.registration.read` で見る |

## session.meta.read

| 項目 | 内容 |
|---|---|
| 目的 | セッションの身元 (作業フォルダ、プロバイダ、人格、始めた時刻) を読む |
| 口 | `GET /v1/meta` |
| 副作用 | なし |
| `waitMs` | 1000 |

応答は `lictor_pid`、`parent_pid`、`cwd`、`start_iso`、`hostname`、`platform`、`wt_session`、`term_program`、`term`、`provider`、
`session_id`、`persona`、`role_label`、`discord`。値の無い項目は `null` にし、項目は省かない。
秘密 (セッションの秘密、本人の印) は入れない。

| 入力・状況 | 期待結果 |
|---|---|
| 登録したセッション | 200。`persona` が入る |
| Concordia を使わないセッション | 200。`session_id`、`persona`、`discord` は `null` |

## session.registration.read

| 項目 | 内容 |
|---|---|
| 目的 | 中の AI とその道具が、自分のセッションの id と、Concordia につながっているかを知る |
| 口 | `GET /v1/concordia/session` |
| 副作用 | なし |
| `waitMs` | 1000 |

| 応答の項目 | 型 | 内容 |
|---|---|---|
| `session_id` | 文字列か null | 登録した id |
| `persona`、`role_label` | JSON、文字列か null | 割り当てられた人格と役割 |
| `concordia_enabled` | 真偽 | 連携を使う設定か。つながっているかではない |
| `discord` | JSON か null | 投稿先の channel の id |

登録先を Nexus へ移した後も (Concordia の `spec/plan/2026-12-22-lictor-execution-side.md`)、この形は変えない。

| 入力・状況 | 期待結果 |
|---|---|
| 登録したセッション | `session_id` が入り、`concordia_enabled` は `true` |
| `LICTOR_DISABLE_CONCORDIA=1` | `session_id` は `null`、`concordia_enabled` は `false` |

## session.state.read

| 項目 | 内容 |
|---|---|
| 目的 | 知らせ、競合、今の作業をまとめて見る |
| 口 | `GET /v1/lictor/state` |
| 副作用 | なし |
| `waitMs` | 1000 |

応答は `{"notify":…,"conflict":…,"task":…}`。三つとも手元の写しで、Concordia には聞かない。競合は 60 秒ごとに更新する。

| 入力・状況 | 期待結果 |
|---|---|
| 起動した直後 | 200。三つとも空の形 |

## session.task.read

| 項目 | 内容 |
|---|---|
| 目的 | 宣言済みの作業を読む |
| 口 | `GET /v1/lictor/task` |
| 副作用 | なし |
| `waitMs` | 1000 |

応答は `{"branch":文字列か null,"desc":文字列か null,"updatedAt":文字列か null}`。

| 入力・状況 | 期待結果 |
|---|---|
| 宣言していない | 200。項目は `null` |

## session.task.write

| 項目 | 内容 |
|---|---|
| 目的 | 中の AI が、今の作業の枝と説明、作業する repo を宣言する |
| 口 | `POST /v1/lictor/task` |
| 副作用 | 手元の作業の状態、作業のスキル、Concordia のセッションの行 (`PATCH`)、イベント。`repo` があれば作業対象の追加 |
| `waitMs` | 7000。Concordia の口を 3 つまで、2 秒ずつ順に待つ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `branch` | 文字列 | `desc` か、どちらか一方。`repo` があれば必須 | git の枝の名前 |
| `desc` | 文字列 | `branch` か、どちらか一方 | - |
| `repo` | 文字列 | 任意 | checkout の絶対パス |

応答は `{"ok":true,"task":{…}}`。`repo` を渡したときは `registration` に登録の結果が入る。

| HTTP | `error` | 条件 | 復旧 |
|---|---|---|---|
| 400 | `at least one of branch or desc must be a string` | どちらも無い | 要求を直す |
| 400 | `repo` についての文 | `branch` が無い、絶対パスでない | 要求を直す |
| 502 | 作業対象の追加に失敗した文 | Concordia が断った、答えない | 登録を確かめてから送り直す |
| 503 | 登録が無い文 | `repo` を渡したが Concordia に登録していない | `repo` を外す |

`repo` の無い宣言は、Concordia が落ちていても 200 を返し、手元だけを更新する。

| 入力・状況 | 期待結果 |
|---|---|
| `desc` だけ | 200。手元とスキルを更新し、Concordia へ送る |
| `repo` と `branch` | 200。`registration` が入る |
| 空の本文 | 400。何も変わらない |

## session.title.write

| 項目 | 内容 |
|---|---|
| 目的 | 端末の題を人が決めた文にする。戻す口は `session.title.reset` |
| 口 | `POST /v1/title`、戻すのは `POST /v1/title/auto` |
| 副作用 | 端末の題。書いた後は自動の題を止め、`auto` で再開する |
| `waitMs` | 1000 |

要求は `text` (文字列、必須)。制御文字を除き、200 文字で切る。`auto` の要求は空。応答はどちらも `{"ok":true}`。
`text` が無ければ 400。詳しい動きは [端末の題](../feature/terminal-title.md)。

| 入力・状況 | 期待結果 |
|---|---|
| ESC を含む `text` | 200。ESC は端末へ出ない |
| `auto` | 200。次の周期で自動の題に戻る |

## session.transcript.read

| 項目 | 内容 |
|---|---|
| 目的 | 包んでいる CLI の transcript の末尾を読む |
| 口 | `GET /v1/transcript?limit=&raw=` |
| 副作用 | なし |
| `waitMs` | 1000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `limit` | 整数 | 任意 (50) | 1〜500。外れた値は端に寄せる |
| `raw` | `1` か `true` | 任意 | 付けると、要約した `frames` の代わりに元の行を `lines` で返す |

応答は `path` (文字列か null)、`available`、`total_lines`、`returned`、`truncated`、`frames` か `lines`。中身は 1 MB までとし、
収まらない分は古い行から落として `truncated:true` を付ける。

| HTTP | 条件 | 復旧 |
|---|---|---|
| 503 | transcript を追っていない (Concordia が無い、端末が無い) | 使わない |

現物との差 (2026-12-25): 呼ぶたびにファイルの全体を読む。

| 入力・状況 | 期待結果 |
|---|---|
| `limit=1` | 最後の 1 行 |
| まだファイルが無い | 200。`available` は `false` |
| 長い道具の出力を含む 500 行 | 1 MB 以下の中身。`truncated:true` |

## session.transcript.repin

| 項目 | 内容 |
|---|---|
| 目的 | 追う transcript のファイルを選び直す |
| 口 | `POST /v1/repin` |
| 副作用 | 追うファイルが変わる |
| `waitMs` | 1000 |

要求の項目は無い。応答は 200 `{"ok":true,"path":"…"}`。選べるファイルが無ければ 409 `{"ok":false,"path":null}`、
追っていなければ 503。

| 入力・状況 | 期待結果 |
|---|---|
| `/clear` の後に新しいファイルができた | 200。`path` は新しいファイル |
| 候補が無い | 409。追うファイルは変わらない |

## session.stat-instructions.read

| 項目 | 内容 |
|---|---|
| 目的 | 中の AI が、定期の状況収集の指示の全文を取りに来る。端末には短い案内だけを打ち込む |
| 口 | `GET /v1/pending-tasks/stat-collect/<id>` |
| 副作用 | なし |
| `waitMs` | 1000 |

応答は `{"instructions":"…"}`。1 件 32 KiB、新しい方から 20 件だけを手元に持つ。無ければ 404 `stat_instructions_not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 届いた id | 200 |
| 21 件より前の id | 404 |

## session.shutdown.run

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 登録を外し、CLI を止め、記録を残してからセッションを終える |
| 口 | `POST /v1/shutdown` |
| 副作用 | 登録の解除、CLI のプロセスの木の停止、transcript の保存 |
| `waitMs` | 1000 |
| `timeoutMs` | 60000。Windows の木の停止の上限 30 秒に、解除、送り終わり、完了の知らせの各 5 秒と、保存の分を足した |
| `retainMs` | セッションが終わるまで。終わるとプロセスが無くなる。結果は `report` の知らせで Concordia に残る |
| `durable` | `false`。終わりは、登録先が受ける完了の知らせで確かめる |
| `cancel` | `none` |
| 同時に進める数 | 1。2 つ目からは `{"ok":true,"already":true}` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `reason` | 文字列 | 任意 (`session-end`) | 200 文字で切る |
| `archive` | 真偽 | 任意 (`true`) | `false` で記録を残さない |

### チェーンの形

```text
session-shutdown
├─ unregister                    登録を外す
├─ stop       after unregister   CLI のプロセスの木を止める
├─ flush      after stop         transcript を送り終える
├─ archive    after flush        記録を保存する
└─ report     after archive      終わったことを登録先へ知らせる
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `unregister` | - | 任意 | なし (外れたかは登録先で分かる) | `registry-unavailable` (再試行不可) | `concordia` の `DELETE /v1/sessions/:id` | 0.1 秒、上限 5 秒 |
| `stop` | `unregister` | 任意 | `alive:真偽` | `stop-failed` (再試行可。プロセスが残る) | 自分 | 0.5 秒、上限 30 秒 |
| `flush` | `stop` | 任意 | なし | `flush-timeout` (再試行不可。送れなかった行が残る) | `concordia` の transcript の口 | 0.2 秒、上限 5 秒 |
| `archive` | `flush` | 任意 | `path:文字列` | `archive-failed` (再試行不可) | 自分 | 0.5 秒、上限 10 秒 |
| `report` | `archive` | 任意 | なし | `registry-unavailable` (再試行不可) | `concordia` の `POST /v1/sessions/:id/session-end-done` | 0.1 秒、上限 5 秒 |

- 深さは 2、単位の数は 6。どれも任意なので、一つが失敗しても次へ進む。
- `report` は「プロセスを止めてよい」の合図なので、必ず最後に出す。

### 応答とエラー

成功の `data` は `archived` (保存した場所か null)。二つ目の要求では `already:true` も入り、段は無い。C++ 版は、要求に `ctx` が
あるときだけ[チェーン](sidecar-http-api.md#チェーン)で答える。要求の形の誤りは 400 `invalid shutdown request`、止める用意が
できていない間は 503 `shutdown not available`。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 1 秒以内に全部終わる | `succeeded`。`archived` が入る |
| 木を止めるのに 10 秒かかる | 1 秒で `pending`。残りは push で届く |
| 登録先が落ちている | `unregister` と `report` は `failed`、根は `succeeded`。記録は残る |
| 二度目の要求 | `already:true`。何も始めない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 全部が終わるまで答えず、`{"ok":true,"archived":…}` を返す。途中の失敗は手元のログにだけ出る |
| 今の相手 | 中の AI (終了のスキル) |
| 変わること | どの段で失敗したかが分かる |
| 並べて動かす間 | 運び方が決まるまで今の口のまま。スキルの文を新しい口に替えてから消す |

## session.succession.exit

| 項目 | 内容 |
|---|---|
| 目的 | 引き継ぎのときに、Concordia が古いセッションを終わらせる |
| 口 | `POST /v1/internal/force-exit` |
| 副作用 | セッションの終了の予約、または即時の終了 |
| `waitMs` | 1000。予約だけで答える |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `immediate` | 真偽 | 任意 (`false`) | `true` ですぐ終える |

応答は `{"ok":true,"mode":"graceful"|"immediate"}`。`graceful` は、5 分のあいだ動きが無いか、30 分たったら終える。
端末が無ければ 503。

現物との差 (2026-12-25、19856b0): 終わったことは呼び出し側へ返らず、
Concordia は登録の切断で知る。

| 入力・状況 | 期待結果 |
|---|---|
| 空の本文 | 200 `graceful`。応答中の CLI は最後まで答える |
| `immediate:true` | 200 `immediate`。すぐ終える |
