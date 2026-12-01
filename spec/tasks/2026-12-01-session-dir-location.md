---
task: session-dir-location
project: Lictor
kind: 実装
created: 2026-12-01
memory_links: []
---

# claude へ渡すセッション用フォルダを ~/.claude の下に作らない

Actio task: `actio:69dc1914-38a9-4e5d-9acc-c7ebdabd21cc`

## 目的

起動ごとの「Adding a new directory」trust 確認 (既定は終了) で担当が止まるのをなくし、
`~/.claude` の下にフォルダを作らない (neco 指示 2026-12-01)。仕様は
`spec/feature/session-dir-location.md`。

## 変更内容

- 置き場所を `~/.lictor/sessions/<id>` にする。
- `--add-dir` をやめ、skill は `--plugin-dir`、読む許可は `--settings` の `Read` rule で渡す。
- claude は plugin の SKILL.md を起動時にしか読まないので、内容は `current.md` に置いて毎回読ませる。
- `~/.claude.json` へセッション用フォルダの trust を書くコードと、その契約 (C-6 / C-7) を削除する。

## 変更境界

- claude の起動だけが変わる。cwd の workspace trust 登録、他 provider、Concordia との通信は変えない。
- skill 名が `lictor:<name>` になる。skill の件数・branch を description に出すのをやめるので、
  保留 task の追加は skill 一覧の更新では claude に伝わらなくなる。
- 起動後に追加した新しい名前の skill は、再起動まで claude に見えない。
- 旧置き場所の残フォルダと、過去に書いた `~/.claude.json` の登録は消さない。

## 復旧方法

このコミットを revert して `npm run build` し、以後に起動するセッションから従来の動作へ戻る。
データと設定の移行は無い。起動中の wrapper は再起動するまで旧コードと旧置き場所のまま。

## 検証

- `tsc --noEmit` と `npm test` を実行する (結果は PR 提出の報告に記載)。
- 未実施: 実 claude の起動。skill の読込、確認画面が出ないこと、Read rule の一致は、claude 2.1.333
  の実行ファイルのコードを読んだ根拠だけで、起動して確かめていない。

## 完了条件

- 起動引数に `--add-dir` が無く、セッション用ファイルが `~/.claude` の下に作られないことを
  node:test で固定する。
- README と DESIGN.md が新しい置き場所と渡し方を説明している。
