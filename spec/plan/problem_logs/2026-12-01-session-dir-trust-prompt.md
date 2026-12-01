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

置き場所を Ars ワークスペース直下の `.lictor/sessions/<id>` に移した。`--add-dir` はワークスペースが
trust 済みのときだけ渡し、trust を書き込むコードは削除した
([仕様](../../feature/session-dir-location.md))。

途中で `~/.lictor/sessions` と `--plugin-dir` の版 (PR #4424) がマージされたが、ユーザーフォルダに
作らないという指示に反するため build せず、続きの変更で置き換えた。

## 併せて見つかった原因

`tests/rename.test.ts`、`permission-proxy.test.ts`、`implementation-tools.test.ts`、`local-server.mjs` は
`SkillInjector` の第 2 引数に一時フォルダを渡していた。その引数は skill 戦略なので、テストを実行する
たびに実際のユーザーフォルダへセッション用フォルダが作られていた。置き場所の指定を必須にし、
テストの走査で固定した。

## Open questions

- 実 claude の起動で確認していない (確認画面が出ないこと、skill の読込)。
- 旧置き場所に残ったフォルダと、過去に書いた `~/.claude.json` の登録は自動では消さない。
- ワークスペースがホーム配下の拠点では、セッション用フォルダ (skill と Lictor の hook) が無効になる。

## Regression guard

`tests/session-dir-location.test.ts`
