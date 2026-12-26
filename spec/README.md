# Lictor 仕様書

Claude Code / Codex CLI をラップする per-session sidecar **Lictor** の仕様。
AIFormat [`FORMAT_SPEC.md`](https://github.com/LUDIARS/AIFormat/blob/main/FORMAT_SPEC.md)
の 6 分類に整理する。詳細な背景・設計判断は [`../DESIGN.md`](../DESIGN.md)、
利用方法は [`../README.md`](../README.md) を参照。

## 構成

```
spec/
├── feature/     # 機能概要（サブシステム別 1 ファイル）
├── interface/   # sidecar HTTP API + Concordia クライアント契約
├── setup/       # セットアップ・環境変数・起動
└── test/        # テスト設計
```

> `data/` は **N/A** — Lictor はステートレスな per-session ラッパで、永続データを
> 持たない（状態は Concordia / env / pty 側）。`plan/` はロードマップを
> [`../DESIGN.md`](../DESIGN.md) §Roadmap に置くため未設置。

## feature 一覧

| ドキュメント | 概要 |
|---|---|
| [pty-wrapping.md](feature/pty-wrapping.md) | node-pty で CLI を子プロセスとしてラップ・I/O 中継 |
| [workspace-trust-seed.md](feature/workspace-trust-seed.md) | enrollment 付き Cc 起動 Claude spawn の初回 trust 設定 |
| [terminal-title.md](feature/terminal-title.md) | OSC 0 端末タイトル制御 + 自動タイトル |
| [keystroke-injection.md](feature/keystroke-injection.md) | TUI への slash / keys / rename / answer 注入 |
| [concordia-integration.md](feature/concordia-integration.md) | セッション登録 / WS 生存 / stat ポーリング / chat・report・event 中継 |
| [session-event-hold.md](feature/session-event-hold.md) | 登録直後の配送イベント保持と、捨てた inject の通知 |
| [pr-submit-diagnostic.md](feature/pr-submit-diagnostic.md) | PR 提出の結果不明時の読み取り照合 |
| [skill-injection.md](feature/skill-injection.md) | per-session SKILL.md 注入 + repo 関連メモリ供給 |
| [session-dir-location.md](feature/session-dir-location.md) | セッション用フォルダの置き場所と、trust 確認を出さない渡し方 |
| [transcript-relay.md](feature/transcript-relay.md) | ラップ中 CLI の transcript 読み取り・転送 |
| [permission-proxy.md](feature/permission-proxy.md) | PreToolUse 許可判断の Concordia 中継 |
| [permission-hold.md](feature/permission-hold.md) | 許可を待つ間に届いた文を止め、済んでから順に流す |
| [delegation-inject.md](feature/delegation-inject.md) | 委託 prompt の自動貼付・送信 |
| [initial-prompt-launch-arg.md](feature/initial-prompt-launch-arg.md) | 最初の依頼文を打鍵せず起動引数で渡す |
| [bridge-session-attach.md](feature/bridge-session-attach.md) | Remote Control (bridge) セッションへの headless Lictor 後付けと、ファイル (郵便受け) による Cc 通知の受け渡し |
| [structor-worktree.md](feature/structor-worktree.md) | worktree の作成・片付け・ブランチ削除を Structor に任せる sidecar `/v1/worktree` と `lictor cli wt` |
| [codex-first-turn-transcript-sequence.md](feature/codex-first-turn-transcript-sequence.md) | App ServerでのCodex ID確定、delegation/interactive分岐、初回`transcript_logs`永続化 |
| [task-protocol.md](feature/task-protocol.md) | 現在タスク/ブランチの宣言と skill 反映 |
| [active-repo-reporting.md](feature/active-repo-reporting.md) | worktreeを本体repo rootへ正準化してCcへ一覧報告 |
| [session-shutdown.md](feature/session-shutdown.md) | unregister・CLI終了・archive・sidecar終了の順序制御 |
| [task-inquiry.md](feature/task-inquiry.md) | Cc completion通知から固定語彙のお伺いを送信 |
| [native-runtime.md](feature/native-runtime.md) | C++ 版の土台 (Node.js 互換の実行環境) |
| [domain-taxonomy.lictor.md](feature/domain-taxonomy.lictor.md) | Anatomia のドメインと層の分け方 |
