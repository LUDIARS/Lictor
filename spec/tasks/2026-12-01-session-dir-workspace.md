---
task: session-dir-workspace
project: Lictor
kind: 実装
created: 2026-12-01
memory_links: []
---

# セッション用フォルダを Ars ワークスペース直下へ移す

Actio task: `actio:69dc1914-38a9-4e5d-9acc-c7ebdabd21cc`。PR #4424 の続き。

## 目的

ユーザーフォルダに作らない (neco 指示 2026-12-01)。trust 確認で担当が止まらないようにする。
仕様は `spec/feature/session-dir-location.md`。

## 変更内容

- 置き場所を `<workspace>/.lictor/sessions/<id>` にし、`.lictor/.gitignore` で追跡から外す。
- `--add-dir` に戻し、ワークスペースルートが trust 済みのときだけ渡す。#4424 の `--plugin-dir` 化は戻す。
- ワークスペースが使えない起動はフォルダ無しで起動し、`lictor.session_dir.unavailable` を送る。
- 実ユーザーフォルダへ作っていた既存テスト 4 本を直す。

## `--add-dir` に戻す理由

claude 2.1.333 のコードでは、trust 済み checkout 内の追加フォルダに確認は出ず、skill は作業フォルダの
内側の追加フォルダからも読まれる。`--plugin-dir` は skill 名の変更、本文と description の起動時固定、
後から追加した skill が見えない、という挙動変更がある。

## 変更境界

- claude の起動と skill の置き場所だけ。cwd の trust 登録、他 provider、Concordia の API は変えない。
- ワークスペースがホーム配下の拠点、解決できない起動では skill と Lictor の hook が無効になる。
- claude の設定でワークスペースルートが未 trust の起動 (別の `CLAUDE_CONFIG_DIR` を含む) は skill が無効になる。
- `~/.claude/lictor/sessions` の残フォルダと過去の `~/.claude.json` の登録は消さない。

## 復旧方法

#4424 とこの変更を revert して `npm run build` し、以後に起動するセッションから従来の動作へ戻る。
データと設定の移行は無い。起動中の wrapper は再起動するまで旧コードのまま。

## 検証

- `tsc --noEmit` エラー無し、`npm test` 733 件中 732 件通過、1 件 skip。
- テスト実行の前後で、ユーザーフォルダと実ワークスペースにセッション用フォルダが増えないことを確認。
- 未実施: 実 claude の起動 (確認画面が出ないこと、skill の読込)。

## 完了条件

- 作成先がワークスペース配下で homedir 配下にならないこと、未 trust のフォルダを `--add-dir` に
  渡さないことを node:test で固定する。
- README と DESIGN.md が置き場所と使えないときの動作を説明している。
