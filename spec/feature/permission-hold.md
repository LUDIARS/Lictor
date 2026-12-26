# 許可を待つ間の文の保留

> Spec ID: `SPEC-PERMISSION-HOLD`

## 目的

Claude が許可を聞いている間に届いた文は、順番のまま止め、許可が済んでから端末へ流す。
許可の画面では Enter が既定の選択を決めるため、文の終わりの Enter を答えにしない。

止める場所は [AskUserQuestion の保留](askquestion-pending-gate.md) と同じ gate で、方針は `"permission"`。
実体は [`../../src/permission-hold.ts`](../../src/permission-hold.ts) と
[`../../src/pending-question-gate.ts`](../../src/pending-question-gate.ts)、C++ 版は
[`../../cpp/src/permission_hold.cpp`](../../cpp/src/permission_hold.cpp)。両版の動きは同じである。

## 開くとき、閉じるとき

許可待ちの Notification が来たら開く。カードを出せなくても (Concordia に未登録でも) 開く。
同じツールの結果がもう出ていれば、遅れて来た通知では開かない。次のどれかで閉じる。

| 契機 | 閉じる許可 |
|---|---|
| カードや登録先からの `allow` / `deny` | その要求 |
| Enter だけの inject (`/enter`、🙄) | いちばん古い 1 つ |
| 端末で打った Enter | いちばん古い 1 つ |
| そのツールの `tool_result` | `tool_use_id` が同じ物。hook が id を渡さない版の Claude では、開いている物すべて |
| 入力待ちの Notification | すべて |

- `ask` は端末で決めるという意味なので、閉じない。
- 端末で打った数字や Esc では閉じない。画面に添え書きをしている途中でも打つためで、`tool_result` を待つ。
- **時間では閉じない。** 画面が残っているかもしれないため。
- 閉じてから 500 ミリ秒待って流す。許可の画面が消え、入力欄に戻るのを待つ。

## 扱い

| 届いた物 | 許可が開いている間 |
|---|---|
| 本文のある inject (人の発言も自動の物も) | 止める。済んだら届いた順に流す |
| 質問への答えのうち、本文で返す物 | 同じく止める |
| Enter だけの inject | 止めた文があっても、すぐ通す。許可への答えになる。picker も開いていれば止める |
| 端末での打鍵、`/v1/keys`、`/v1/answer` | そのまま通す |
| `/v1/slash`、`/v1/rename`、`/v1/runtime/model-effort` | 409 `permission_pending`。何も書かない。済んでから送り直してよい |
| submit の見張りの Enter | 押さない。回数にも数えない |

ask マーカーの質問も開いていれば、許可が済んだときに流すのは、質問が止めない文 (人の発言) だけである。

## 流せなかったとき

止める文は 50 件まで。超えたら古い物から捨てる。許可が済まないままセッションが終わったら、残りを捨てる。
どちらも 1 件ずつ `lictor.inject.dropped` で送り手へ知らせる (`stage` は `question_gate`。
[通知](session-event-hold.md#通知))。本文は載せない。

## 試験

[`../../tests/permission-hold.test.ts`](../../tests/permission-hold.test.ts) と
[`../../cpp/tests/test_permission_answer.cpp`](../../cpp/tests/test_permission_answer.cpp) が、同じ場面を両版で確かめる。
