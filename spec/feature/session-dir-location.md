# セッション用フォルダの置き場所と claude への渡し方

## 目的

claude へ渡すセッション用フォルダを Ars ワークスペース直下に作り、ユーザーフォルダには作らない。
起動時の workspace trust 確認 (「Adding a new directory … Is this a directory you created or one
you trust?」、既定は終了) を出さない。

実装: [`../../src/session-dir.ts`](../../src/session-dir.ts)、
[`../../src/session-store.ts`](../../src/session-store.ts)、
[`../../src/claude-session-launch.ts`](../../src/claude-session-launch.ts)、
[`../../src/skill-injector.ts`](../../src/skill-injector.ts)。

## SPEC-SESSION-DIR-LOCATION

### 置き場所

- セッション用フォルダは `<workspace>/.lictor/sessions/<sessionId>`。
- skill、hook 設定、依頼文の複製、ask マーカーの system prompt は全てこの下。終了処理でフォルダごと消す。
- `<workspace>/.lictor/.gitignore` を `*` にして、ワークスペースの git 追跡から外す。ワークスペースの
  `.gitignore` は変えない。
- ユーザーフォルダ (homedir 配下。`~/.claude` と `~/.lictor` を含む) には作らない。

### ワークスペースルートの解決

1. env `LUDIARS_ROOT`、`CONCORDIA_WORKSPACE_ROOT`、`EXCUBITOR_ARS_ROOT`、`ARS_ROOT` の順で、
   最初に値があるもの。
2. どれも無ければ、cwd の祖先で `.claude/hooks/harness-guard.mjs` を持つフォルダ。

解決結果が絶対パスの実在フォルダで、homedir の外 (link の実体も) でなければ使わない。
最初に見つかった値が使えないときに次の候補や別の場所へは切り替えない。

### claude の起動引数

- ワークスペースルート自体が claude の設定 (`CLAUDE_CONFIG_DIR` があればその下の `.claude.json`)
  で `hasTrustDialogAccepted: true` のときだけ、`--add-dir <sessionDir>` を渡す。
- Lictor は trust を書き込まない。判定はフォルダを作る時点で行う。Cc spawn の cwd trust 登録
  (`workspace-trust-seed.md`) より前なので、その起動で初めて trust される場合は skill が無効になる。
- Concordia がある起動では、`<sessionDir>/lictor-hook-settings.json` を `--settings` で渡す。

### 使えないときの動作

起動は続け、session event `lictor.session_dir.unavailable` (`reason`, `provider`。path は載せない) を
best-effort で送る。

| reason | セッション用フォルダ | claude への影響 |
|---|---|---|
| `workspace-root-unresolved` / `-not-absolute` / `-missing` / `-in-user-home` | 作らない | skill、Lictor の hook (権限中継、transcript の束縛)、ask マーカー、依頼文の引数渡しが無効 |
| `session-dir-create-failed` | 作れない | 同上 |
| `workspace-untrusted` | 作る | `--add-dir` を渡さないので skill が無効。依頼文は打鍵経路。hook と ask マーカーは有効 |

## 渡し方の選択理由

`--add-dir` を使う (`--plugin-dir` は使わない)。

- claude 2.1.333 は追加フォルダが trust 済み checkout の中にあれば確認を出さない。
- 追加フォルダの skill は作業フォルダの内側でも読み込まれ、`.claude/skills` の変更は監視される。
- `--plugin-dir` は skill 名が `lictor:<name>` になり、本文と description が起動時の内容で固定され、
  後から追加した skill が見えない。

## claude の挙動の根拠と未確認

2.1.333 の実行ファイルに含まれるコードを読んで確認した (起動はしていない)。この拠点の設定で
ワークスペースルートが trust 済みであることは確認した。

未確認 (実 claude の起動が必要): 確認画面が出ないこと、skill が読み込まれること。

## テスト

`tests/session-dir-location.test.ts` は、一時ワークスペースと一時ホームで、起動引数とセッション用
ファイルを作る関数を実行し、次を固定する。

- 作成先がワークスペース配下で、homedir 配下に何も作らないこと
- 未 trust のワークスペースでは `--add-dir` を渡さず、設定を書き換えないこと
- 解決できない / homedir 配下のワークスペースでは、フォルダを作らず理由を返すこと
- `src/` がホームから path を作らず、`--add-dir` を trust 確認の外で組み立てないこと。
  `tests/` が置き場所を指定せずに `SkillInjector` を作らないこと
