# claude 起動がセッション用フォルダの trust 確認で止まる

- Status: fixed in source (build と実 claude の起動での確認は未実施)
- Detected: 2026-11-17 以降繰り返し (3 回目の指摘: 2026-12-01)
- Actio task: `actio:69dc1914-38a9-4e5d-9acc-c7ebdabd21cc`

## Symptom

Cc が立てた担当が「Adding a new directory … Is this a directory you created or one you trust?」で
止まった (2026-12-01 に 2 件)。既定が No, exit なので Enter で担当が終了する。

## Cause

Lictor は起動のたびに `~/.claude/lictor/sessions/<id>` を作って `--add-dir` で渡していた。claude は
追加フォルダの workspace trust を確認する。前回の対処は `~/.claude.json` へ trust を起動前に
書き込むもので、dist に入った状態でも確認が出た。書き込みが効かなかった理由は特定していない。

## Resolution

置き場所を `~/.lictor/sessions/<id>` に移し、`--add-dir` をやめて `--plugin-dir` と `--settings` の
Read 許可で渡す。trust を書き込むコードは削除した
([仕様](../../feature/session-dir-location.md))。

## Open questions

- 実 claude の起動で確認していない (skill の読込、確認画面が出ないこと、Read 許可の一致)。
- 旧置き場所に残ったフォルダと、過去に書いた `~/.claude.json` の登録は自動では消さない。

## Regression guard

`tests/session-dir-location.test.ts`
