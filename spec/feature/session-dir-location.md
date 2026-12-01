# セッション用フォルダの置き場所と claude への渡し方

## 目的

claude へ渡すセッション用フォルダを `~/.claude` の下に作らず、起動時の workspace trust 確認
(「Adding a new directory … Is this a directory you created or one you trust?」、既定は終了) を
出さない。

実装: [`../../src/session-dir.ts`](../../src/session-dir.ts)、
[`../../src/claude-session-launch.ts`](../../src/claude-session-launch.ts)、
[`../../src/skill-injector.ts`](../../src/skill-injector.ts)、
[`../../src/live-skills.ts`](../../src/live-skills.ts)。

## SPEC-SESSION-DIR-LOCATION

### 置き場所

- セッション用フォルダは `~/.lictor/sessions/<sessionId>`。`~/.claude` の下には作らない。
- skill (session plugin)、設定ファイル、依頼文の複製、ask マーカーの system prompt は全てこの下。
- 終了処理でフォルダごと消す。

```
~/.lictor/sessions/<id>/
  plugin/
    .claude-plugin/plugin.json      name = "lictor"
    skills/<name>/SKILL.md          claude が起動時に読む
    skills/<name>/current.md        現在の内容
  lictor-hook-settings.json
  ask-marker-system-prompt.txt
  initial-prompt.md
```

### claude の起動引数

- `--add-dir` にセッション用フォルダを渡さない。設定の `additionalDirectories` にも入れない。
- `--plugin-dir <sessionDir>/plugin` で skill を渡す。skill 名は `lictor:<name>` になる。
- `--settings <sessionDir>/lictor-hook-settings.json` に
  `permissions.allow = ["Read(//<sessionDir>/**)"]` を入れる (Windows は `//c/...`)。Concordia が
  ある起動では hook も同じファイルに入れる。Concordia が無く、呼び出し元が `--settings` を
  渡している起動では、このファイルを渡さない (その場合セッション用ファイルの Read は claude の
  確認になる)。
- `~/.claude.json` にセッション用フォルダの trust を書かない。

### skill の内容更新

claude は plugin の SKILL.md を起動時に読んで保持し、`--plugin-dir` のフォルダは監視しない。

- `SKILL.md` には name、description、`current.md` を毎回 Read する指示だけを書く。
- 内容は `current.md` に書く。途中の書き換えは次の呼び出しから反映される。
- 起動後に初めて作る skill と、起動後の description の変更は claude に反映されない。内容が後から
  届く `lictor-pending-tasks` / `lictor-conflicts` / `lictor-current-task` /
  `lictor-session-state` は、Concordia がある起動では spawn 前に空の状態で作り、description を
  固定する。

## claude の挙動の根拠と未確認

2.1.333 の実行ファイルに含まれるコードを読んで確認した (起動はしていない)。

- 追加フォルダの trust 確認は `--add-dir` の値に対して出る。
- 追加フォルダが trust 済みでなければ確認を出す (親フォルダの trust や元の cwd で免れる場合がある)。
- skill の監視対象は user / project の skill・command・agent と追加フォルダ。
- plugin skill の本文は読込時の内容を使う。

未確認 (実 claude の起動が必要): `--plugin-dir` の skill が読み込まれること、確認画面が出ない
こと、Read の permission rule が一致して依頼文を確認なしで読めること。

## テスト

`tests/session-dir-location.test.ts` は、claude の起動引数とセッション用ファイルを作る関数を
一時ホームで実行し、次を固定する。

- `~/.claude` の下に何も作らないこと
- 起動引数に `--add-dir` が無く、設定にも追加フォルダが無いこと
- `src/` が `--add-dir` 引数と `.claude/lictor` の path を組み立てていないこと
