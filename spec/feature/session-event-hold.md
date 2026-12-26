# 登録直後の配送イベント保持

## 目的

Concordia は登録応答の約 1.5 秒後に最初の inject を一度だけ流し、受け取りを確認せず再送もしない。
Lictor が reactor を組めるのは sidecar と skill の準備後なので、その間に届いた分を失わずに持ち、
届けられずに捨てたものは Concordia に分かる形で残す。

実装: [`../../src/session-channel.ts`](../../src/session-channel.ts)、
[`../../src/session-event-relay.ts`](../../src/session-event-relay.ts)、
[`../../src/inject-report.ts`](../../src/inject-report.ts)、
[`../../src/startup-inject-gate.ts`](../../src/startup-inject-gate.ts)。

## SPEC-SESSION-EVENT-HOLD

### 接続

- 登録直後に `/ws?session=<id>` を 1 本だけ開き、reactor の準備後も張り替えない。
- 登録処理は接続の成立を最大 1 秒待ってから進む。失敗・時間切れでも起動は続ける。

### 保持

- reactor を差す (attach) までは、自セッション宛ての `session.inject`、`question.answered`、
  `taskflow.completion_detected` と直近の `hello` を保持する。他のイベントは保持しない。
- attach で `hello`、配送イベントの順に、配送イベントは到着順に流す。以降は素通しする。
- 切断が attach より先なら、保持している `hello` は捨てる。
- 配送イベントの上限は 50 件、保持期限は 120 秒。
- TUI の準備前に届いた `question.answered` のうち、picker / ask マーカー以外の質問への回答は、
  inject と同じ起動直後の保留に載せ、準備後に本文として送る。
- Claude の MCP 承認画面またはフォルダ信頼画面を検出したら、SessionStart が確認済みでも
  通常入力欄の表示まで保留する。準備完了後の待機中に検出した場合も配送を取り消して待ち直す。
  直近出力から確認画面の文言が消えた後も保留する。`LICTOR_STARTUP_INJECT_NOTIFY_MS` は
  `lictor.inject.held_startup` を 1 回送るためのしきい値で、配送の期限にはしない。

### 通知

配送イベントを捨てるたびに session event を 1 件送る (best-effort。本文は載せない)。

```json
{ "kind": "lictor.inject.dropped",
  "payload": { "stage": "pre_attach", "reason": "hold_expired",
               "event_type": "session.inject", "source": "...", "chars": 123,
               "provider": "claude" } }
```

| stage | reason | 場面 |
|---|---|---|
| `pre_attach` | `hold_queue_full` | attach 前の保持が上限を超え、古いものを捨てた |
| `pre_attach` | `hold_expired` | attach 前に保持期限を超えた |
| `pre_attach` | `session_ending` | attach できないまま終了した |
| `dispatch` | `delivery_failed` | reactor へ渡す処理が例外で失敗した (保持分を流すときを含む) |
| `dispatch` | `session_ending` | 接続を閉じる途中で届いた |
| `startup_gate` | `delivery_failed` | 保留を解いて流す処理が例外で失敗した |
| `startup_gate` | `hold_queue_full` | 起動直後の保留 (上限 20 件) があふれた |
| `startup_gate` | `session_ending` | TUI の準備完了前に終了した |
| `question_gate` | `hold_queue_full` | [許可を待つ間の保留](permission-hold.md) (上限 50 件) があふれ、古いものを捨てた |
| `question_gate` | `session_ending` | 質問か許可が済む前に終了した |
| `delivery` | `pty_not_attached` | 書き込み先の pty が無い |

起動直後の保留に載せた回答を捨てた場合、`event_type` は `session.inject`、`source` は
`concordia-question-answer` になる。

### 範囲外

- 接続が成立する前、または切断から再接続までの間に流れたイベントは受け取れない。Concordia が
  再送しないため、Lictor 側では復元も通知もできない。
- 内容が空になった inject (sanitize 後) は従来どおり stderr のログだけ。

この挙動と調査記録は Actio `actio:6e94e978-883b-4ebb-9dba-3f76da5493d7` および
[対応記録](../tasks/2026-12-03-startup-dialog-inject-hold.md) を参照。
