---
title: セッションの起動の API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# セッションの起動の API

ほかのサービスが Lictor に頼む、ただ一つの「呼ばれてから始まる」仕事である。今は CLI の起動そのもので、HTTP の口は無い。

起動の持ち主は、2026-12-22〜23 の決定で Concordia から Nexus へ移る (Concordia の
`spec/plan/2026-12-22-lictor-execution-side.md`)。登録、状態、許可の問い合わせの相手も Nexus になる。この文書では、起動した側を
「呼び出し元」、登録を受ける側を「登録先」と書く。移した後は、どちらも `nexus` である。

## session.launch.run

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、包んだ AI のセッションを起動し、使えるようになるまでと、頼んだ仕事の結果までを受け取る |
| 口 | CLI `lictor <claude\|codex\|agy> [引数…]`。チェーン (運び方は未確定) |
| 版 | 1。単位の `name` と `result` の意味の変更は互換でない |
| 認証と認可 | 同じ利用者のプロセスの起動。登録には、起動のときに渡された登録の札 (enrollment) を使う |
| 副作用 | プロセス、作業フォルダの変更、登録、AI の利用枠 |
| 使う相手 | `nexus`、`concordia` (移すまで)。人が `cli` で始めたときは、呼び出し元が無いのでチェーンを出さない |
| `waitMs` | 1000 |
| `timeoutMs` | 14760000 (4 時間 6 分)。委託の一つの応答の上限 4 時間に、準備の段の上限を足した |
| `retainMs` | 3600000。登録先が持つ |
| `durable` | `true`。Lictor が落ちても、登録先に残った行を `interrupted` で終える |
| `cancel` | `cooperative`。CLI のプロセスの木を止める |
| 同時に進める数 | 呼び出し元が決める。Lictor は 1 プロセスで 1 セッション |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `provider` | 文字列 | 必須 | `claude`、`codex`、`agy` |
| `cwd` | 文字列 | 必須 | ある作業フォルダの絶対パス |
| `spawnId` | Id | 必須 | 呼び出し元が付ける。登録したセッションとの突き合わせに使う |
| `model`、`effort` | 文字列 | 任意 | `provider` の値 |
| `promptFile` | 文字列 | 任意 | 最初の指示のファイルの絶対パス。UTF-8、64 KiB まで |
| `until` | 文字列 | 任意 (`ready`) | `ready` は入力を受けられるまで、`result` は最初の指示の応答が終わるまで |

秘密 (登録の札、本人の印) は環境変数で渡し、要求にもログにも書かない。

### チェーンの形

```text
session-launch
├─ register                       登録先に登録する
├─ sidecar     after register     sidecar を開き、ポートを知らせる
├─ agent       after sidecar      端末を用意して CLI を起動する
├─ ready       after agent        入力を受けられる画面になったと確かめる
├─ prompt      after ready        最初の指示を渡し、届いたと確かめる (promptFile があるとき)
├─ work        after prompt       応答が終わるまで待つ (until が result のとき)
└─ close       after work         記録を残して終える (until が result のとき)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `register` | - | 必須 | `sessionId:Id` | `registry-unavailable` (再試行可)、`enrollment-refused` (再試行不可) | 登録先 | 0.2 秒、上限 10 秒 |
| `sidecar` | `register` | 必須 | `port:整数` | `listen-failed` (再試行可) | 自分 | 0.1 秒、上限 5 秒 |
| `agent` | `sidecar` | 必須 | `pid:整数` | `cli-not-found` (再試行不可)、`cli-exited` (再試行不可。`detail` に終了コード) | 自分 | 1 秒、上限 30 秒 |
| `ready` | `agent` | 必須 | `screen:文字列` | `needs-human` (再試行不可。信頼の確認などで人を待っている)、`ready-timeout` (再試行不可) | 自分 | 3 秒、上限 60 秒 |
| `prompt` | `ready` | 必須 | `accepted:真偽, attempts:整数` | `prompt-not-accepted` (再試行不可) | 自分 | 3 秒、上限 180 秒 |
| `work` | `prompt` | 必須 | `outcome:文字列, summary:文字列 (4000 文字まで), usage:{ input:整数, output:整数 }` | `turn-failed`、`turn-timeout` (再試行不可。`effect` は `partial`) | 自分 (AI の応答) | 数分〜数時間、上限 4 時間 |
| `close` | `work` | 任意 | `archived:文字列` | `archive-failed` (再試行不可) | 自分。段は [`session.shutdown.run`](sidecar-session.md#sessionshutdownrun) と同じ | 1 秒、上限 60 秒 |

- 深さは 2。単位の数は 8 以下。`promptFile` が無ければ `prompt` から先を、`until` が `ready` なら `work` から先を木に入れない。
- 並列の段は無い。前の段の結果が無いと始められないためである。
- `register` の `sessionId` が届いたら、呼び出し元は画面に出してよい。`ready` の前に入力を送らない。
- `work` の `summary` は AI の文である。呼び出し元は指示として読まない。
- AI の作業を自動でやり直さない。`work` が始まった後の失敗は、呼び出し元が作業フォルダを見てから決める。

### 応答とエラー

成功の `data` は、`until` が `ready` なら `sessionId` と `port`、`result` なら `outcome`、`summary`、`usage` を足す。`pending` の間は
`data` を入れない。

| `code` | `retryable` | 条件 | 復旧 |
|---|---|---|---|
| `LICTOR_INVALID_ARGUMENT` | 0 | 要求の表に合わない、`cwd` が無い | 要求を直す |
| `LICTOR_PROVIDER_UNSUPPORTED` | 0 | 知らない `provider` | 要求を直す |
| `CHAIN_CONFLICT` | 0 | 同じ `spawnId` で内容が違う | 新しい `spawnId` で出す |

根の失敗は `child-failed`。どの段で止まったかは `trace` で分かる。

### 起動の札が断られたとき

起動の札 (`CONCORDIA_SPAWN_ID`) は一度だけ使える。二つ目の起動は、登録先が 401 (札が知らない物か使用済み) か 409 で断る。
このとき Lictor は、同じ仕事を二度始めないために、CLI を起動せず、理由を標準エラーに書いて終了コード 1 で終わる。

| 登録の結果 | Lictor の動き |
|---|---|
| 札があり、401 か 409 | 起動しない |
| 札があり、つながらない、返事が無い、ほかの失敗 | 今までどおり単独で動く。同じ仕事が二つ動いているかは分からない |
| 札が無い (人が `lictor claude` を打った) | 今までどおり。どの失敗でも単独で動く |
| 包んだ CLI の中で打った (`LICTOR_PID` があり、札は受け継いだだけ) | 今までどおり単独で動く |

登録先が札を忘れたとき (Concordia を起動の直後に再起動した、5 分を過ぎた) も 401 になるので、起動しない。起動元からやり直す。

### 段の知らせ (C++ 版)

登録先が起動したセッションでは、Lictor が段の終わりを一つずつ登録先へ知らせる。実装は
[`../../cpp/src/launch_stages.cpp`](../../cpp/src/launch_stages.cpp)。運び方は [セッションの登録先](session-registry-client.md) と同じ。

- **知らせる条件**: 登録先を設定してあり、登録の札 (`CONCORDIA_SPAWN_ID`) を渡されたとき。ほかの始め方では何も送らない。
- **形**: `{ stage, status, result }` か、失敗なら `{ stage, status, reason, retryable, exitCode }`。`register` は登録で分かるので送らない。
- **順番**: 一つずつ順に送る。届かなければ 1 秒空けて 3 回まで送る。登録を外す前に、残りを送り終える (上限 5 秒)。
- **待つ範囲**: `LICTOR_INITIAL_PROMPT_FILE` があれば `prompt` まで、`LICTOR_LAUNCH_UNTIL=result` もあれば `close` まで。後者は子へ渡さない。

| 段 | 済んだとみなす時 |
|---|---|
| `agent` | CLI が 1 秒生きていた、または入力を受けられる画面になった |
| `ready` | 起動直後の入力を止めておく仕組みが開いた ([起動直後の入力](../feature/session-event-hold.md))。確認の画面が `LICTOR_STARTUP_INJECT_NOTIFY_MS` 続いたら `needs-human` |
| `prompt` | AI の記録に最初の利用者の発言が出た。引数で渡せないときは画面に打ち込む。Enter の打ち直しも尽きたら `prompt-not-accepted` |
| `work` | AI の記録に、応答の終わりが出た (Claude Code と Codex)。補助の AI の応答は数えない |
| `close` | 終了の手順で記録を残した。登録を外した後に知らせる |

- `work` が終わったら、成功でも失敗でも、Lictor がセッションを終える。
- `usage` の `input` は、キャッシュから読んだ分を含む。`summary` は最後の発言で、4000 文字で切る。
- CLI が後から落ちたときは、そのとき進めていた段が `cli-exited` になる。
- 起動した側が `session.stop` を配送したら、`/v1/shutdown` と同じ手順で終える。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| `until:"ready"` で、1 秒以内に使える | `succeeded`。`sessionId` と `port` |
| CLI の起動に 8 秒かかる | 1 秒で `pending`。`register` と `sidecar` の結果が入っている。残りは push |
| 作業フォルダの信頼の確認で止まる | `ready` は `failed` (`needs-human`)。セッションは残り、人が端末で答えれば使える |
| CLI がすぐ落ちる | `agent` は `failed` (`cli-exited`)。後の段は `skipped`。登録は外れている |
| 指示が画面に入らない | `prompt` は `failed`。`attempts` が分かる |
| `until:"result"` の途中で取り消す | CLI が止まったら `cancelled`。作業フォルダの変更は残る |
| 途中で Lictor が落ちる | 登録の切断で分かり、登録先が根を `failed` (`interrupted`) で終える |
| 同じ `spawnId` で二度起動する | 二つ目の CLI を起動しない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | Concordia が端末を開き、`lictor` を起動する。端末が開いた時点で成功とみなし、その後の失敗は呼び出し元へ返らない |
| 今の相手 | Concordia (TS 版) の起動の処理。C++ 版の Concordia は起動を持たない |
| 変わること | どの段まで進んだかと、失敗の理由が返る |
| 並べて動かす間 | 今の起動の仕方 (引数と環境変数) は変えずに残し、段の知らせを足す。人が `lictor claude` を直接打つ使い方は、ずっと残す |

**運び方の注意。** 端末につないだ CLI の標準出力は画面そのものなので、「標準出力に封筒を一行ずつ出す」形は使えない。Lictor から
登録先への接続 (`/ws`) か、別に渡した管で運ぶ。AIFormat で CLI の運び方を決めるときに、この場合を含める必要がある。
