---
title: 実装の道具の API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# 実装の道具の API

中の AI が、作業の場所の登録、サービスの操作、審査への提出、PR の提出、worktree の用意を頼む口である。どれも、ほかのサービスか
子プロセスの終わりを待つので、チェーンとする。待ち受け、認証、大きさの上限、共通の error は
[sidecar の共通の契約](sidecar-http-api.md) に従う。

**C++ 版は、要求に `ctx` があるときだけチェーンで答える** ([チェーンの運び方](sidecar-http-api.md#チェーン))。`ctx` が無い要求には、
今までどおり終わってから今の形で答える。TS 版はチェーンを持たない。

どの API にも共通の値は次のとおり。違うものだけを各節に書く。

| 項目 | 値 |
|---|---|
| 版 | 1。項目の追加は互換、単位の `name` と `result` の意味の変更は互換でない |
| 認証と認可 | loopback。`session_id` は sidecar が付ける |
| 使う相手 | `lictor-cli` (中の AI) |
| `waitMs` | 1000 |
| `retainMs` | 3600000。セッションが終わるまで |
| `durable` | `false`。sidecar はセッションと一緒に終わる。副作用のある単位は、実行した側の記録で確かめる |

`durable` を `false` にするのは、チェーンの仕様の「副作用のある操作は `true`」から外れる。sidecar は再起動せず、終わったセッションの
結果を待つ相手 (中の AI) も一緒にいなくなるためである。この例外を認めるかは、AIFormat の側で決める。

## work.binding.write

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 作業フォルダから repo、枝、プロジェクトを割り出し、セッションに結び付ける |
| 口 | `POST /v1/implementation-tools/bind`、CLI `lictor cli implement begin` |
| 副作用 | セッションの登録の行 |
| `timeoutMs` | 30000 |
| `cancel` | `none` |
| 同時に進める数 | セッションに 1。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `cwd` | 文字列 | 必須 | checkout の絶対パス。空白だけは不可 |
| `task` | 文字列 | 必須 | 空白だけは不可 |

### チェーンの形

```text
binding-write
├─ inspect                  repo、origin、枝を git で調べる
└─ save    after inspect    プロジェクトを決めて登録を書き換える
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `inspect` | - | 必須 | `branch:文字列` | `invalid-cwd`、`git-not-repository`、`unnamed-branch` (再試行不可)、`git-timeout` (再試行可) | `concordia` | 0.2 秒、上限 20 秒 |
| `save` | `inspect` | 必須 | `projectCode:文字列` | `project-not-registered`、`project-ambiguous`、`stale-session` (再試行不可)、`persistence-failed` (再試行可) | `concordia` | 0.1 秒、上限 5 秒 |

深さは 2、単位の数は 3。

### 応答とエラー

成功の `data` は `branch`、`projectCode`。失敗の理由は、今の口の `reason` の `_` を `-` に替えた語になる。答えが無ければ `save` が
`upstream-unavailable`、`effect` は `unknown`。要求の形の誤りは 400、登録が無ければ 503。

今の口は、断られると 409 `{"error":"implementation_bind_failed","reason":…,"stage":…,"binding":"unchanged"|"unknown"}`、結果が
分からないと 502 `implementation_bind_result_unknown` を返す。`binding` が `unknown` のときは、登録を見てから決める。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 登録済みの repo | 1 秒以内に `succeeded` |
| git が 5 秒かかる | 1 秒で `pending`。続きは push |
| git の repo でない | `inspect` は `failed`、`save` は `skipped`。登録は変わらない |
| 書き換えの途中で切れる | `effect` は `unknown`。自動ではやり直さない |

### 切り替え

今の口は終わるまで答えない。C++ 版は Concordia を最長 30 秒待つ。

## work.service.operate

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | テストの宣言を出し、サービスを起動、停止、再起動し、宣言を外すまでを一度に頼む |
| 口 | `POST /v1/implementation-tools/service`、CLI `lictor cli implement service` |
| 副作用 | テストの宣言、サービスの状態 |
| `timeoutMs` | 2100000。Excubitor のビルドの上限 30 分に、宣言、再起動、解放の分を足した |
| `cancel` | `none`。Excubitor に頼んだ操作を途中で止める口が無く、宣言を必ず外す必要もあるため |
| 同時に進める数 | セッションに 1。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `service_code` | 文字列 | 必須 | カタログのコード。空白だけは不可 |
| `action` | 文字列 | 必須 | `start`、`stop`、`restart` |
| `note` | 文字列 | 任意 | 宣言に添える文 |

### チェーンの形

```text
service-operate
├─ session                       宣言を持っている間の全体
│  ├─ claim                      テストの宣言。競合が無いかを確かめる
│  └─ operate   after claim      Excubitor がサービスを操作する
└─ release      after session    宣言を外す (必ず行う)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `session` | - | 任意 | `outcome:文字列` | `child-failed` | 自分 | 子の合計 |
| `session` の `claim` | - | 必須 | `claimId:Id, recorded:真偽, conflicts:{ session:Id, service:文字列 }[]` | `testing-claim-conflict` (再試行不可。`detail` に相手)、`testing-claim-unavailable` (再試行可) | `concordia` の `POST /v1/testing/claim` | 0.1 秒、上限 5 秒 |
| `session` の `operate` | `claim` | 必須 | `state:文字列, version:文字列` | `service-not-found` (再試行不可)、`excubitor-unreachable` (再試行可)、`excubitor-failed` (再試行不可) | `excubitor` のサービス操作。その下に取得、ビルド、起動、生存確認が入る | 数秒〜数分、上限 30 分 |
| `release` | `session` | 任意 | `released:真偽` | `release-failed` (再試行可。宣言は 60 分で切れる) | `concordia` の `POST /v1/testing/release` | 0.1 秒、上限 30 秒 |

- 深さは 3、単位の数は 5。Excubitor が段ごとに答えるようになったら、`operate` の下に入れる (深さは 5 まで、`unitLimit` は 20)。
- `claim` の結果は、成功なら `recorded`、競合なら `conflicts`。`operate` が答えを受け取れなければ `excubitor-outcome-unknown`。
- `ctx` の無い要求の操作が動いている間は、根が `operation-in-progress` で失敗する。
- `session` は失敗しても `release` へ進むよう任意とする。根の結果は `session` の `outcome` で決め、操作が失敗していれば根も
  `failed` (`operate-failed`) にする。
- Concordia が止まっているときの `start` だけは、宣言なしで進めて `recorded:false` を返す。止まった Concordia を起こすためである。
  `stop` と `restart` は `testing-claim-unavailable` で断る。

### 応答とエラー

`data` は `claim` (`released`、`release_failed`、`unrecorded`)。`state` と `version` は、Excubitor が答えるようになったら足す。要求の形の誤りは 400、登録が無ければ 503。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 1 秒以内に止まる | `succeeded`。`claim` は `released` |
| ビルドに 10 分かかる `restart` | 1 秒で `pending`。段ごとに push が届き、最後に `succeeded` |
| ほかのセッションが同じサービスを試している | `claim` は `failed`。相手のセッションが分かる。操作はしない |
| 操作が失敗する | 根は `failed`。宣言は外れている |
| 宣言を外せない | 根は `succeeded`、`claim` は `release_failed` |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | Lictor が段を順に行い、終わるまで答えない (Excubitor を最長 31 分待つ)。応答は次の表 |
| 今の相手 | 中の AI (`lictor cli implement service`) |
| 変わること | 段ごとに `pending` と push で返す |
| 並べて動かす間 | 運び方が決まるまで、今の口と今の応答の形を残す |

今の口の応答は、どれも 200 で `{ok, reason?, conflicts?, control?, claim?}`。`control` は Excubitor の応答をそのまま入れる。

| `reason` | 条件 | 復旧 |
|---|---|---|
| `testing_claim_conflict` | ほかのセッションが同じサービスを試している。相手は `conflicts` に入る。操作はしていない | 相手と調整する |
| `testing_claim_unavailable` | 宣言を出せない (断られた、答えが無い)。操作はしていない | Concordia を確かめる |
| `service_not_found` | カタログに無い | コードを確かめる |
| `excubitor_unreachable` | Excubitor につながらない。操作はしていない | Excubitor を確かめる |
| `excubitor_failed` | Excubitor が失敗を返した。`control` に理由 | `control` を見る |
| `excubitor_outcome_unknown` | 頼んだ後に答えが無い。動いたかもしれない | サービスの状態を見てから決める |
| `operation_in_progress` | このセッションの前の操作がまだ終わっていない | 終わりを待つ |

| `claim` | 意味 |
|---|---|
| `released` | 宣言を外した |
| `release_failed` | 30 秒試したが外せなかった。宣言は 60 分で切れる |
| `unrecorded` | Concordia が止まっていたので、宣言なしで `start` した |

- Excubitor の場所は、環境変数 `CONCORDIA_EXCUBITOR_URL`、`EXCUBITOR_URL` の順に見て、無ければ `http://127.0.0.1:17332`。
- Excubitor の記録には `x-excubitor-actor: lictor:<session id>` で、どのセッションの操作かを残す。
- Lictor が先に終わるときは、操作の終わりを待たずに 503 `sidecar closed` を返す。宣言は 60 分で切れる。
- TS 版は、これまでどおり Concordia の同じ path へ中継する。C++ 版の Concordia には、その口が無い。
- 宣言の口は、C++ 版の Concordia では `CONCORDIA_WORKFLOW_TEST_ENABLED=1` でないと 409 `workflow_disabled` を返し、`testing_claim_unavailable` になる。

## work.review.submit

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 結び付けた作業の local PR を審査へ出す。もう出ていれば審査し直す |
| 口 | `POST /v1/implementation-tools/review`、CLI `lictor cli implement review` |
| 副作用 | Revisor の local PR と審査 |
| `timeoutMs` | 120000。受け付けまで。審査の終わりは待たない |
| `cancel` | `none` |
| 同時に進める数 | セッションに 1。超えたら `CHAIN_BUSY` |

要求の項目は無い (空の JSON)。

### チェーンの形

```text
review-submit
├─ resolve                  結び付けた repo と枝を引く
└─ submit   after resolve   Revisor へ出す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `resolve` | - | 必須 | なし | `binding-missing` (再試行不可)、`concordia-unavailable` (再試行可) | `concordia` | 0.1 秒、上限 5 秒 |
| `submit` | `resolve` | 必須 | `prId:Id, state:文字列, retried:真偽` | `submit-refused` (再試行不可)、`submit-unknown` (再試行不可。`effect` は `unknown`) | `revisor` の提出 | 1 秒、上限 90 秒 |

深さは 4 まで、単位の数は 8 以下。

### 応答とエラー、受け入れケース

成功の `data` は `prId`、`state` (`submitted`、`resubmitted`)、`retried`。登録が無ければ 503。Concordia は断った段を分けて答えないので、
断られたら `submit` を `submit-refused` にし、`result.reason` に語を入れる。

| 入力・状況 | 期待結果 |
|---|---|
| 初めての提出 | `succeeded`。`retried` は `false` |
| 解析に 20 秒かかる | 1 秒で `pending`。続きは push |
| 結び付けが無い | `resolve` は `failed` (`binding-missing`) |
| 出した後の答えが無い | `submit` は `failed` (`submit-unknown`)。提出の一覧を見て確かめる |

### 切り替え

今の口は Concordia へ中継して終わるまで待つ。最長 120 秒待つ。C++ 版の Concordia にはこの口が無いので、
[`work.pr.submit`](#workprsubmit) と同じ `POST /v1/prs/local/direct` を使う形へ寄せる。

## work.pr.submit

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 指定した checkout の枝を、結び付け無しで local PR に出す |
| 口 | `POST /v1/pr/submit`、CLI `lictor cli pr submit` |
| 副作用 | Revisor の local PR と審査 |
| `timeoutMs` | 120000 |
| `cancel` | `none` |
| 同時に進める数 | セッションに 1。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo_path` | 文字列 | 必須 | checkout の絶対パス |
| `branch` | 文字列 | 任意 | 省くと、今の枝 |

### チェーンの形

```text
pr-submit
├─ checkout                  枝と commit を確かめる
└─ submit   after checkout   Revisor へ出す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `checkout` | - | 必須 | `branch:文字列` (要求にあるとき) | `concordia-unavailable` (再試行可) | `concordia` | 0.2 秒、上限 10 秒 |
| `submit` | `checkout` | 必須 | `prId:Id, state:文字列` | `submit-refused` (再試行不可)、`submit-unknown` (再試行不可。`effect` は `unknown`) | `revisor` の提出 | 1 秒、上限 90 秒 |

深さは 4 まで、単位の数は 8 以下。審査の進み具合は、Revisor の側のチェーンで見る。

### 応答とエラー、受け入れケース

成功の `data` は `prId`、`state`、`retried`。出さなかった理由は `submit` の `result.reason` に入る。要求の形の誤りは 400、登録が無ければ 503。

| 入力・状況 | 期待結果 |
|---|---|
| 1 秒以内に受け付け | `succeeded` |
| 受け付けに 30 秒かかる | 1 秒で `pending`。続きは push |
| 送った後に切れる | `submit` は `failed` (`submit-unknown`)。[結果不明時の照合](../feature/pr-submit-diagnostic.md)を案内し、自動では出し直さない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | Concordia の `POST /v1/prs/local/direct` を最長 90 秒待つ。CLI は 120 秒待つ。結果が分からないと 502 `pr_submission_result_unknown` |
| 今の相手 | 中の AI |
| 変わること | 「結果が分からない」がほぼ無くなる。切れても、受け付けの記録を読み直せる |
| 並べて動かす間 | 運び方が決まるまで今の口のまま |

現物との差 (2026-12-25、19856b0): 待ちの順 (15 秒 < 90 秒 < 120 秒) は逆転していない。

## work.worktree.operate

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | worktree の作成、片付け、枝の削除を Structor に任せる |
| 口 | `POST /v1/worktree`、CLI `lictor cli wt` |
| 副作用 | 作業フォルダ、枝、依存のつなぎ |
| `timeoutMs` | 185000。Structor を待つ上限 180 秒に、答えを受け取る分を足した |
| `cancel` | `none`。git の途中で止めない |
| 同時に進める数 | セッションに 1。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `op` | 文字列 | 必須 | `add`、`remove`、`prune`、`link-deps`、`branch-remove` |
| `repo` | 文字列 | `add`、`prune`、`branch-remove` | 絶対パス |
| `path` | 文字列 | `add`、`remove` | 絶対パス |
| `worktree` | 文字列 | `link-deps` | 絶対パス |
| `branch` | 文字列 | `add`、`branch-remove` | git の枝の名前 |

その `op` に無い項目は 400 `unexpected_field`。

### チェーンの形

```text
worktree-operate
├─ check                 前提を確かめる (無い変更、同じ名前の枝など)
└─ apply   after check   git と依存の操作
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `check` | - | 必須 | なし (断る理由は `error` に入る) | `refused` (再試行不可。`detail` に Structor の理由) | Structor (子プロセス) | 0.5 秒、上限 30 秒 |
| `apply` | `check` | 必須 | `path:文字列, branch:文字列` | `structor-failed` (再試行不可)、`structor-outcome-unknown` (再試行不可。`effect` は `unknown`) | Structor (子プロセス) | 5 秒、上限 150 秒 |

深さは 2、単位の数は 3。Structor が段ごとの結果を出すまでは、`apply` の一つだけで返す。断った理由も `apply` の失敗 (`refused`、
`invalid-request`、`structor-unavailable`) になり、`result` に Structor の `code` と `message` が入る。

### 応答とエラー、受け入れケース

今の応答は `op`、`status`、`exit_code`、`error`、`result` などを持つ。`status` と HTTP の対応は次のとおりで、作り直した後も残す。

| `status` | HTTP | 意味 | 再試行 |
|---|---|---|---|
| `done` | 200 | 終わった | - |
| `usage` | 400 | 要求の誤り | 不可 |
| `refused` | 409 | 前提に合わず断った | 不可。手で直さず、理由を読む |
| `unavailable` | 503 | Structor が無い | 不可 |
| `error` | 502 | 失敗か、結果が分からない | 不可 |

| 入力・状況 | 期待結果 |
|---|---|
| 1 秒以内に終わる `prune` | `succeeded` |
| 依存のつなぎに 40 秒かかる `add` | 1 秒で `pending`。続きは push |
| 同じ名前の枝がある `add` | `check` は `failed` (`refused`)。何も作られない |
| 180 秒で終わらない | `apply` は `failed` (`structor-outcome-unknown`)、`effect` は `unknown`。状態を読んで確かめる |

### 切り替え

今の口は Structor が終わるまで最長 180 秒答えない。その間、処理の枠を 1 つ使う。相手は中の AI と `lictor cli wt` で、終了コード 3
(拒否) の意味は変えない。
