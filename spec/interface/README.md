---
title: Lictor の API の一覧
type: interface
service: lictor
domain: session-coordination
status: draft
---

# Lictor の API の一覧

Lictor の外から呼ばれる口をすべて載せる。書式は AIFormat の `FORMAT_API.md`、仕事を単位に分けて返す決まりは
AIFormat の `protocol/stateful-process-chain.md` (以下「チェーンの仕様」) に従う。
2026-12-25 に C++ 版 (`cpp/src/sidecar.cpp`、main の 19856b0) を一つずつ読んで作った。

- HTTP の口は全部で 46。セッションごとに `127.0.0.1` の空きポートで待ち受ける。共通の決まり (大きさ、待ち、認証、error) は
  [sidecar の共通の契約](sidecar-http-api.md) にまとめ、各 API の節には繰り返さない。
- `waitMs` と `timeoutMs` は宣言で、計った値ではない。今の動きとの差は、各節の「現物との差」に書く。
- `チェーン (運び方は未確定)` は、HTTP、WebSocket、CLI で運ぶ形が AIFormat で決まるのを待っている。それまで、今の口のまま動かす。
- 相手の略号: `lictor-cli` は中の AI と人が使う `lictor cli`、`hook` は Claude Code のフック、`concordia`・`nexus`・
  `excubitor` は各サービス。

## 起動

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`session.launch.run`](session-launch.md#sessionlaunchrun) | CLI `lictor <claude\|codex\|agy>` | チェーン (運び方は未確定) | 1000 / 14760000 | あり | `nexus`、`concordia` (Nexus へ移すまで)、`cli` |

## セッションの状態と画面の題

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`health.read`](sidecar-session.md#healthread) | `GET /api/health` | 単発 | 1000 / - | なし | 点検の道具 |
| [`health.legacy.read`](sidecar-session.md#healthread) | `GET /v1/health` | 単発 | 1000 / - | なし | `lictor-cli` |
| [`version.read`](sidecar-session.md#healthread) | `GET /v1/version` | 単発 | 1000 / - | なし | `lictor-cli` |
| [`session.meta.read`](sidecar-session.md#sessionmetaread) | `GET /v1/meta` | 単発 | 1000 / - | なし | `lictor-cli`、`concordia` |
| [`session.registration.read`](sidecar-session.md#sessionregistrationread) | `GET /v1/concordia/session` | 単発 | 1000 / - | なし | `lictor-cli`、Concordia の MCP |
| [`session.state.read`](sidecar-session.md#sessionstateread) | `GET /v1/lictor/state` | 単発 | 1000 / - | なし | `lictor-cli` |
| [`session.task.read`](sidecar-session.md#sessiontaskread) | `GET /v1/lictor/task` | 単発 | 1000 / - | なし | `lictor-cli` |
| [`session.task.write`](sidecar-session.md#sessiontaskwrite) | `POST /v1/lictor/task` | 単発 | 3000 / - | あり | `lictor-cli` |
| [`session.title.write`](sidecar-session.md#sessiontitlewrite) | `POST /v1/title` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`session.title.reset`](sidecar-session.md#sessiontitlewrite) | `POST /v1/title/auto` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`session.transcript.read`](sidecar-session.md#sessiontranscriptread) | `GET /v1/transcript` | 単発 | 1000 / - | なし | `concordia` |
| [`session.transcript.repin`](sidecar-session.md#sessiontranscriptrepin) | `POST /v1/repin` | 単発 | 1000 / - | あり | `concordia` |
| [`session.stat-instructions.read`](sidecar-session.md#sessionstat-instructionsread) | `GET /v1/pending-tasks/stat-collect/<id>` | 単発 | 1000 / - | なし | 中の AI |
| [`session.shutdown.run`](sidecar-session.md#sessionshutdownrun) | `POST /v1/shutdown` | チェーン (運び方は未確定) | 1000 / 60000 | あり | 中の AI (終了のスキル) |
| [`session.succession.exit`](sidecar-session.md#sessionsuccessionexit) | `POST /v1/internal/force-exit` | 単発 | 1000 / - | あり | `concordia` |

## スキルと作業フォルダの読み取り

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`skill.list`](sidecar-workspace.md#skilllist) | `GET /v1/skill` | 単発 | 1000 / - | なし | `lictor-cli` |
| [`skill.write`](sidecar-workspace.md#skillwrite) | `POST /v1/skill` | 単発 | 1000 / - | あり | `lictor-cli`、`concordia` |
| [`skill.delete`](sidecar-workspace.md#skilldelete) | `DELETE /v1/skill/<name>` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`workspace.file.read`](sidecar-workspace.md#workspacefileread) | `GET /v1/fs/read` | 単発 | 1000 / - | なし | `concordia` |
| [`workspace.file.list`](sidecar-workspace.md#workspacefilelist) | `GET /v1/fs/list` | 単発 | 1000 / - | なし | `concordia` |
| [`workspace.file.search`](sidecar-workspace.md#workspacefilesearch) | `GET /v1/fs/grep` | 単発 | 5000 / - | なし | `concordia` |

## 端末への入力

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`input.keys.send`](sidecar-input.md#inputkeyssend) | `POST /v1/keys` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`input.answer.send`](sidecar-input.md#inputanswersend) | `POST /v1/answer` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`input.slash.send`](sidecar-input.md#inputslashsend) | `POST /v1/slash` | 単発 | 1000 / - | あり | `lictor-cli` |
| [`input.rename.send`](sidecar-input.md#inputrenamesend) | `POST /v1/rename` | 単発 | 1000 / - | あり | `lictor-cli`、`concordia` |
| [`input.model-effort.send`](sidecar-input.md#inputmodel-effortsend) | `POST /v1/runtime/model-effort` | 単発 | 2000 / - | あり | `concordia` |
| [`input.permission.answer`](sidecar-input.md#inputpermissionanswer) | `POST /v1/internal/permission-response` | 単発 | 1000 / - | あり | `concordia` |

## Concordia への中継

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`relay.chat.send`](sidecar-relay.md#relaychatsend) | `POST /v1/chat` | 単発 | 3000 / - | あり | `lictor-cli` |
| [`relay.report.append`](sidecar-relay.md#relayreportappend) | `POST /v1/report` | 単発 | 3000 / - | あり | 中の AI |
| [`relay.event.send`](sidecar-relay.md#relayeventsend) | `POST /v1/event` | 単発 | 3000 / - | あり | `lictor-cli` |
| [`relay.conflict.read`](sidecar-relay.md#relayconflictread) | `GET /v1/conflicts` | 単発 | 3000 / - | なし | `lictor-cli` |
| [`relay.collaboration.read`](sidecar-relay.md#relaycollaborationread) | `GET /v1/collaboration` | 単発 | 1000 / - | なし | 中の AI |
| [`relay.collaboration.send`](sidecar-relay.md#relaycollaborationsend) | `POST /v1/collaboration/message` | 単発 | 5000 / - | あり | 中の AI |
| [`relay.collaboration.answer`](sidecar-relay.md#relaycollaborationanswer) | `POST /v1/collaboration/answer` | 単発 | 5000 / - | あり | 中の AI |
| [`relay.taskflow-task.create`](sidecar-relay.md#relaytaskflow-taskcreate) | `POST /v1/taskflow/tasks` | 単発 | 3000 / - | あり | 中の AI |
| [`relay.delegation.invoke`](sidecar-relay.md#relaydelegationinvoke) | `POST /v1/delegation/invoke` | チェーン (運び方は未確定) | 1000 / 14760000 | あり | 中の AI |
| [`relay.cloud-work.run`](sidecar-relay.md#relaycloud-workrun) | `POST /v1/cloud-work/runs` | チェーン (運び方は未確定) | 1000 / 300000 | あり | 中の AI |

## 実装の道具

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`work.binding.write`](sidecar-work.md#workbindingwrite) | `POST /v1/implementation-tools/bind` | チェーン (運び方は未確定) | 1000 / 30000 | あり | `lictor-cli` |
| [`work.service.operate`](sidecar-work.md#workserviceoperate) | `POST /v1/implementation-tools/service` | チェーン (運び方は未確定) | 1000 / 2100000 | あり | `lictor-cli` |
| [`work.review.submit`](sidecar-work.md#workreviewsubmit) | `POST /v1/implementation-tools/review` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `lictor-cli` |
| [`work.pr.submit`](sidecar-work.md#workprsubmit) | `POST /v1/pr/submit` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `lictor-cli` |
| [`work.worktree.operate`](sidecar-work.md#workworktreeoperate) | `POST /v1/worktree` | チェーン (運び方は未確定) | 1000 / 180000 | あり | `lictor-cli` |

## フックの受け口

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`hook.permission.observe`](sidecar-relay.md#hookpermissionobserve) | `POST /v1/internal/permission-check` | 単発 | 1000 / - | あり (手元の控え) | `hook` |
| [`hook.notification.post`](sidecar-relay.md#hooknotificationpost) | `POST /v1/internal/notification` | 単発 | 1000 / - | あり | `hook` |
| [`hook.question.post`](sidecar-relay.md#hookquestionpost) | `POST /v1/internal/ask-question` | 単発 | 3000 / - | あり | `hook` |
| [`hook.file.send`](sidecar-relay.md#hookfilesend) | `POST /v1/internal/send-file` | 単発 | 10000 / - | あり | `hook` |

## CLI の対応

`lictor cli` は、子の環境変数 `LICTOR_PORT` の sidecar を呼ぶだけで、独自の契約を持たない。終了コードは 0 が成功、
1 が失敗、2 が使い方の誤り、3 が Structor の拒否 (`wt` だけ)。

| サブコマンド | 呼ぶ API |
|---|---|
| `title`、`title-auto`、`rename` | `session.title.write`、`session.title.reset`、`input.rename.send` |
| `meta`、`health`、`session`、`state`、`version` | `session.meta.read`、`health.legacy.read`、`session.registration.read`、`session.state.read`、`version.read` |
| `slash`、`clear`・`compact`・`help`・`cost`・`export`・`init`・`model` | `input.slash.send` |
| `keys`、`enter`・`down`・`up`・`esc`、`answer` | `input.keys.send`、`input.answer.send` |
| `chat`、`event`、`conflicts` | `relay.chat.send`、`relay.event.send`、`relay.conflict.read` |
| `skill list\|set\|delete`、`task get\|set` | `skill.*`、`session.task.*` |
| `implement begin\|service\|review`、`pr submit`、`wt …` | `work.*` |
| `permission-hook`、`notification-hook`、`ask-question-hook`、`send-file-hook` | `hook.*`。sidecar が無くても終了コードは 0 |
| `permission-audit`、`session-id-hook`、`attach-hook`、`attach-deliver`、`local-agent` | sidecar を呼ばない。HTTP の契約は無い |

現物との差 (2026-12-25、19856b0): 知らないサブコマンドの案内文に、`wt`・`slash`・`keys`・`answer` などが載っていない。
`pr submit` (120 秒) を除いて、CLI の側に短い期限が無い。

## Lictor が呼ぶ側の契約

[Concordia クライアント契約](concordia-client.md) に、Lictor が頼る Concordia の口をまとめる。
セッションの登録と配送だけを別のサービスへ送る設定は、[セッションの登録先](session-registry-client.md) と、そこへ取り次ぐ[常駐](registry-link.md) にある (既定では使わない)。
