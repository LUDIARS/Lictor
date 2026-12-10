# Remote Control セッションへの Lictor 後付け (bridge attach)

## 目的

dots・Duet などが Remote Control (`claude rc`) 経由でこの PC に起こしたローカルセッションでも、
`lictor claude` で起動したセッションと同じく Concordia (Cc) と連携できるようにする
(project claim、`lictor cli task set`、chat、Cc からの指示・通知、Revisor local PR の提出)。

実装: [`../../src/attach/`](../../src/attach/)、
[`../../src/concordia-session.ts`](../../src/concordia-session.ts)、
[`../../src/live-state.ts`](../../src/live-state.ts)。

## 背景

Remote Control が起こすセッションは `claude --print --sdk-url … --input-format stream-json`
として headless で動く (`CLAUDE_CODE_ENVIRONMENT_KIND=bridge`)。 TUI が無いので pty でラップできず、
`lictor claude` を通らない。 そのため `LICTOR_PORT` が無く、 skill (`concordia` /
`lictor-task-protocol` / `revisor-cc-workflow`) は「Cc 連携は無効」 として止まっていた。

## SPEC-BRIDGE-ATTACH

### 起動 (SessionStart hook)

- `lictor cli attach-hook` を SessionStart hook として全セッションに登録する。
- 次の全てを満たすときだけ、 detached の `lictor attach` を起こす (`src/attach/attach-policy.ts`)。
  - `LICTOR_PORT` が無い (pty ラップ済みのセッションは対象外)
  - `LICTOR_ATTACH` が `0` でなく、 `LICTOR_DISABLE_CONCORDIA` が `1` でない
  - `CLAUDE_CODE_ENVIRONMENT_KIND` が対象の種別 (既定 `bridge`、 `LICTOR_ATTACH_KINDS` で
    カンマ区切りに変更可)。 `LICTOR_ATTACH=1` は種別を問わず attach させる
  - hook 入力の `session_id` が妥当で、 `CLAUDE_PID` (claude 本体の pid) が分かる
- 同じ claude セッションに生きた attach が既にあれば起こさない (resume / compact でも hook は来る)。
- hook は登録ファイルができるまで最大 10 秒待ち、 additionalContext で attach できたことと
  使えない操作 (打鍵系) を伝える。 `CLAUDE_ENV_FILE` があれば `LICTOR_PORT` を書き足す。
- hook は失敗しても常に exit 0。 セッションの起動を止めない。

### attach プロセス (`lictor attach`)

- pty を持たない。 持つのは sidecar HTTP (loopback 限定)、 Concordia 登録と WebSocket、
  stat / active-repo / branch の定期反映、 inject の受信箱。
- Concordia へは pty ラップと同じ `lictor-<uuid>` で登録し、 `wrapped_by: "lictor"` を保つ
  (Cc の inject 受け手判定がこれを見る)。 追加で `lictor_mode: "attach"`、 `claude_session_id`、
  `claude_pid`、 `claude_environment_kind`、 分かれば `transcript_path` を載せる。
- 寿命は claude 本体に結び付ける。 5 秒ごとに `CLAUDE_PID` の生存を確かめ、 居なくなったら
  登録ファイルを消し、 Concordia の登録を解いて終わる。
- Cc の終了要求 (force-exit / graceful-exit) では Lictor だけが離れる。 claude 本体は kill しない
  (Remote Control のセッションはクラウド側が持ち主)。
- ログは `<workspace>/.lictor/attached/<claude-session-id>.log` (stderr のみ)。

### 登録ファイルとポート解決

- `<workspace>/.lictor/attached/<claude-session-id>.json` に
  `{claude_session_id, claude_pid, lictor_pid, port, concordia_session_id, cwd, started_at}` を置く。
  ワークスペースは [session-dir-location](session-dir-location.md) と同じ解決で、 ユーザーフォルダには置かない。
- 書き込みは一時ファイルからの rename。 削除は自分 (`lictor_pid`) の記録だけ。
- `lictor attach` プロセスが死んでいる記録は無効として扱う。
- `lictor cli` は `LICTOR_PORT` が無いとき、 env の `CLAUDE_CODE_SESSION_ID` で登録ファイルを引く
  (`src/attach/attach-port.ts`)。 他セッションの id を推測しない。

### Cc からの指示・通知の受け渡し

- pty が無いので打鍵できない。 `session.inject` と `question.answered` の本文は受信箱へ積む
  (1 件 16,000 文字・50 件まで。 超えた古いものは捨てて件数を伝える)。
- `lictor cli attach-deliver <Event>` を PostToolUse / UserPromptSubmit / Stop hook に登録する。
  hook は sidecar の `POST /v1/attach/inbox/drain` で受信箱を空にし、
  - PostToolUse / UserPromptSubmit: `hookSpecificOutput.additionalContext` で渡す
  - Stop: `{decision: "block", reason}` でターンを終わらせず、 通知へ対応させる
- pty ラップ配下 (`LICTOR_PID` がある) では何もしない。

### 制約 (この版で扱わないもの)

- セッションが完全に止まっている (ターン外) 間に届いた通知は、 次の発言・ツール実行・ターン終了まで
  受信箱に留まる。 止まっているセッションを Lictor から起こす手段は無い。
- 端末が無いので、 タイトル・rename・slash・keys・AskUserQuestion picker の打鍵確定は使えない (503)。
- transcript の中継 (Discord への応答転送・ask マーカーの検出) は行わない。 transcript_path は
  Concordia へ登録時に渡す。
- skill の注入 (`--add-dir`) は起動後にできないため行わない。

## 設定 (hook の登録)

Remote Control のセッションはワークスペース外 (例: `E:/Document`) を cwd にすることがあるため、
hook はユーザー設定 (`~/.claude/settings.json`) に置く。 attach の対象外では即 no-op で抜ける。

```json
{
  "hooks": {
    "SessionStart": [{ "hooks": [{ "type": "command", "command": "lictor cli attach-hook", "timeout": 20 }] }],
    "PostToolUse": [{ "matcher": ".*", "hooks": [{ "type": "command", "command": "lictor cli attach-deliver PostToolUse", "timeout": 5 }] }],
    "UserPromptSubmit": [{ "hooks": [{ "type": "command", "command": "lictor cli attach-deliver UserPromptSubmit", "timeout": 5 }] }],
    "Stop": [{ "hooks": [{ "type": "command", "command": "lictor cli attach-deliver Stop", "timeout": 5 }] }]
  }
}
```

## テスト

[`../../tests/bridge-attach.test.ts`](../../tests/bridge-attach.test.ts): 判定、 引数の往復、 受信箱、
hook 出力、 登録ファイル (置き場所・生存・自分の記録だけ消す)、 ポート解決。
