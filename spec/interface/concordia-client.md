# Concordia クライアント契約

Lictor は Concordia（loopback `127.0.0.1:11111`、`CONCORDIA_HOST`/`CONCORDIA_PORT`
で変更可）に対する **クライアント** として振る舞う。`LICTOR_DISABLE_CONCORDIA=1`
で全連携を skip（v0.0 相当の単独動作）。呼び出しは best-effort で、失敗しても
ラッパ本体は継続する。実装は [`../../src/concordia.ts`](../../src/concordia.ts)。

## Lictor が依存する Concordia エンドポイント

| 用途 | Concordia 側 | タイミング |
|---|---|---|
| セッション登録 | `POST /v1/sessions` | 起動時（生成 session id + cwd + persona 要求） |
| 生存通知 | `GET /ws?session=<id>`（WS 接続維持） | 起動〜終了。切断で lost 判定、heartbeat POST 不要 |
| stat 送信 | `POST /v1/stat/<id>` | 10 分周期（git ブランチ/未push/未マージ等を収集） |
| chat 中継 | `POST /v1/chat` | `/v1/chat` 受信時 |
| 日報追記 | `POST /v1/reports/<id>/append` | `/v1/report` 受信時 |
| イベント | `POST /v1/sessions/<id>/event` | `/v1/event`・タイトル更新・タスク宣言時 |
| 競合確認 | `GET /v1/monitor/conflicts` | `/v1/conflicts` 受信時 + 60s ポーリング |
| pending tasks | `GET /v1/sessions/<id>/pending-tasks` | 60s ポーリング（`lictor-pending-tasks` skill 反映） |
| Discord channel | `GET /v1/sessions/<id>/discord-channels` | 起動時（session/meta channel id を保持） |
| タスク宣言 | `PATCH /v1/sessions/<id>`（branch/desc） | `/v1/lictor/task` 受信時 |
| 委託起動 | `POST /v1/delegation/invoke` | `/v1/delegation/invoke` 中継時（`parent_session_id` 刻印 + 秘密ヘッダー付与） |
| クラウド投入 | `POST /v1/cloud-work/runs` | `/v1/cloud-work/runs` 中継時（`session_id` 刻印 + 秘密ヘッダー付与） |
| タスク作成 | `POST /v1/taskflow/tasks` | `/v1/taskflow/tasks` 中継時（`session_id` 刻印 + 秘密ヘッダー付与） |
| 終了 | `DELETE /v1/sessions/<id>` | 終了時（`report` フィールドを受領） |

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
