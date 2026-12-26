# Concordia クライアント契約

Lictor は Concordia（loopback `127.0.0.1:11111`、`CONCORDIA_HOST`/`CONCORDIA_PORT`
で変更可）に対する **クライアント** として振る舞う。`LICTOR_DISABLE_CONCORDIA=1`
で全連携を skip（v0.0 相当の単独動作）。呼び出しは best-effort で、失敗しても
ラッパ本体は継続する。実装は [`../../cpp/src/concordia.cpp`](../../cpp/src/concordia.cpp) と
[`../../cpp/src/concordia_session.cpp`](../../cpp/src/concordia_session.cpp) (TS 版は `../../src/concordia.ts`)。

## Lictor が依存する Concordia エンドポイント

2026-12-25 に C++ 版 (19856b0) の呼び出しを読み、C++ 版の Concordia (枝 `cpp/kiyaku-8-fuzz`、fa4a8ab) と突き合わせた。
「C++ 版」の列は、その Concordia に口があるかを示す。待ちが `-` のものは期限を付けておらず、既定の 10 分まで待つ。

| 用途 | Concordia 側 | タイミング | 待ち | C++ 版 |
|---|---|---|---|---|
| セッション登録 | `POST /v1/sessions` | 起動時（生成 session id + cwd + persona 要求） | - | 404 `not_ported` |
| 生存通知と配送 | `GET /ws?session=<id>`（WS 接続維持） | 起動〜終了。切断で lost 判定、heartbeat POST 不要。1 秒から 30 秒まで空けてつなぎ直し、1008 で断られたら止める | - | 無い |
| 登録の更新 | `PATCH /v1/sessions/<id>`（`lictor_port`、branch/desc） | 起動時、`session.task.write` 受信時 | `session.task.write` は 2 秒。ほかは - | 404 `not_ported` |
| 作業対象の追加 | `PATCH /v1/sessions/<id>/working-targets` | `repo` 付きの `session.task.write` 受信時 | 2 秒 | 404 `not_ported` |
| 終了 | `DELETE /v1/sessions/<id>` | 終了時（`report` フィールドを受領） | 5 秒 | 404 `not_ported` |
| 終了の完了 | `POST /v1/sessions/<id>/session-end-done` | 記録を残した後 | 5 秒 | 404 `not_ported` |
| stat 送信 | `POST /v1/stat/<id>` | 10 分周期（git ブランチ/未push/未マージ等を収集） | - | 404 `not_ported` |
| transcript 送信 | `POST /v1/sessions/<id>/transcript-frame` | 新しい行ごと。3 回まで送り直す | 2 秒 | 404 `not_ported` |
| イベント | `POST /v1/sessions/<id>/event` | `relay.event.send`・タイトル更新・タスク宣言時 | `relay.event.send` とタスク宣言は 2 秒。ほかは - | 404 `not_ported` |
| pending tasks | `GET /v1/sessions/<id>/pending-tasks` | 60s ポーリング（`lictor-pending-tasks` skill 反映） | - | 404 `not_found` |
| Discord channel | `GET /v1/sessions/<id>/discord-channels` | 起動時（session/meta channel id を保持） | - | 404 `not_found` |
| 許可のカード | `POST /v1/sessions/<id>/permission-request` | `hook.notification.post` 受信時 | 2 秒 | 404 `not_ported` |
| 質問のカード | `POST /v1/sessions/<id>/pending-question`、`answer-question`、その解決 | `hook.question.post`、端末で答えた時 | 2 秒 | 404 `not_ported` |
| chat 中継 | `POST /v1/chat` | `relay.chat.send`、`hook.file.send` 受信時 | 2 秒。添付のある `hook.file.send` は 8 秒 | 無い |
| 日報追記 | `POST /v1/reports/<id>/append` | `relay.report.append` 受信時 | 2 秒 | 404 `not_ported` |
| お伺い | `POST /v1/inquiry` | 作業の終わりの知らせを受けた時 | - | 無い |
| 協働 | `GET /v1/delegation/runs…`、`POST /v1/sessions/<id>/inject` など | `relay.collaboration.*` 受信時、つなぎ直しの後 | 2 秒 | 404 `not_ported` |
| 委託起動 | `POST /v1/delegation/invoke` | 中継時（`parent_session_id` 刻印 + 秘密ヘッダー付与） | 120 秒 | 404 `not_ported` |
| クラウド投入 | `POST /v1/cloud-work/runs` | 中継時（`session_id` 刻印 + 秘密ヘッダー付与） | 300 秒 | 無い |
| タスク作成 | `POST /v1/taskflow/tasks` | 中継時（`session_id` 刻印 + 秘密ヘッダー付与） | 2 秒 | 無い |
| 単発の費用 | `POST /v1/cost/one-shots` | 手元で単発の推論を動かした後 | - | 無い |
| 実装の道具 | `POST /v1/implementation-tools/{bind,review}` | `work.*` 受信時 | `bind` 30 秒、`review` 120 秒 | 無い |
| 競合確認 | `GET /v1/monitor/conflicts` | `relay.conflict.read` 受信時 + 60s ポーリング | 2 秒 | ある |
| local PR の提出 | `POST /v1/prs/local/direct` | `work.pr.submit` 受信時 | 90 秒 | ある。要求の項目と、結果不明の文の形も合う |
| テストの宣言 | `POST /v1/testing/{claim,release}` | `work.service.operate` 受信時 | 5 秒 | ある。`CONCORDIA_WORKFLOW_TEST_ENABLED=1` でないと 409 `workflow_disabled` |

### C++ 版の Concordia との突き合わせ

- C++ 版の Concordia は、セッションの登録、配送、委託、実装の道具を持たない。登録と委託は Nexus が受ける決定
  (Concordia の `spec/plan/2026-12-22-lictor-execution-side.md`、2026-12-22〜23) で、その受け口は Nexus にまだ無い。
- そのため、**Concordia を C++ 版へ替えると、今の Lictor は登録できず、中継の口のほとんどが失敗する。** 残るのは競合確認、
  local PR の提出、サービスの操作だけになる。Lictor の側は、登録に失敗しても単独で動き続ける。
- 替える前に要る「登録先を分ける設定」は、C++ 版の Lictor に入った ([セッションの登録先](session-registry-client.md))。設定が無いときは、
  今と同じ動きをする。登録先を分けると、委託・実装の道具・協働は Concordia に秘密を添えずに送るので、これらの行き先が決まるまでは切り替えない。

## セッション秘密と本人の端末印（`actio:ac7a1717-06f5-43c6-b291-168cd44fb1e1`）
- **本人の印（端末起動）**: 起動時に `CONCORDIA_OWNER_STAMP`（32 文字以上、制御文字不可）を
  `process.env` から 1 度だけ取り出し、大文字小文字を区別せず全キーを削除する（ラップする AI
  子プロセスへ絶対に継承しない）。`concordia_spawn_id` の無い直接端末起動で
  `POST /v1/sessions` を送るときだけ `x-concordia-owner-stamp` ヘッダーに添える。
- **セッションごとの秘密**: `POST /v1/sessions` の応答 JSON が任意フィールド
  `session_secret?: string | null` を返した場合、`ConcordiaClient` はメモリ内（非列挙 private
  フィールド）にだけ保持し、ディスク・ログ・HTTP 応答・子プロセス env には出さない。以後の
  Concordia 向け HTTP 要求には `x-concordia-session-id` と `x-concordia-session-secret` の組を
  自動で添える。応答に `session_secret` が無い古い Concordia 相手でも従来どおり動作する。
- 実装: [`../../src/session-secret.ts`](../../src/session-secret.ts)。
- **漏洩防止**: HTTP エラー診断や stderr ログへ `session_secret` / `ownerStamp` の平文を出さない。
  本文を短く切るときは、 伏せてから切る (先に切ると、 境目で割れた秘密の前半が残る)。
- **実装**: TS 版は `src/session-secret.ts`、 C++ 版は `cpp/src/session_secret.cpp`。 送る条件は同じ。

## 注意
- `reportAppend`だけが上流404かつ`error: "report_not_found"`を本文や識別子を保持しない
  `ReportNotFoundError`へ変換する。他の応答・メソッドの既存エラー処理は維持する。
- Concordia の上記契約が壊れると Lictor の互換面に影響する。Concordia 側の
  破壊的変更時は Lictor の対応バージョンを bump する。
- Discord 中継は Lictor 仲介（anti-crosstalk）: Lictor が session/meta channel id を
  保持し、全 chat 中継に `session_id` + `discord_channel_id` を刻むため AI は
  セッション名を呼ばない。詳細は `Concordia/spec/feature/discord-lictor-relay.md`。
