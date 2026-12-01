# 最初の依頼文の起動引数渡し

## 目的

起動直後の最初の依頼文を PTY へ打鍵すると、TUI が入力を受け付ける前や確認画面の表示中は
本文ごと消える。依頼文をファイルで受け取り、起動引数で wrapped CLI に渡す。

実装: [`../../src/initial-prompt.ts`](../../src/initial-prompt.ts)、
[`../../src/initial-prompt-echo.ts`](../../src/initial-prompt-echo.ts)。

## SPEC-INITIAL-PROMPT-ARG

### 入力

- env `LICTOR_INITIAL_PROMPT_FILE` に依頼文ファイルの絶対 path を渡す。CLI オプションは持たない
  (provider の引数はそのまま子へ渡す方針のため)。
- この env は子プロセスへ引き継がない。

### 検査

- path から C0 / DEL を除く。除いた結果が空なら指定なしと同じ。
- 絶対 path で、存在する通常ファイルで、64 KiB 以下で、厳密な UTF-8 であること
  (先頭 BOM は除く)。端末制御を除き、改行を LF に揃え、前後の空白を落とした結果が空でないこと。
- 上限超過は切り詰めない。

### 受け渡し

- 検査に通った本文を Lictor セッションディレクトリ
  (`<workspace>/.lictor/sessions/<id>/`、`--add-dir` 済み) の `initial-prompt.md` へ書く。
  `--add-dir` を渡せない起動では `session-dir-missing` として従来経路に戻る。
  受け取るファイルの置き場所は問わない (呼び出し元は起動前に session id を知れない)。
  引数に載る path は常にセッションディレクトリ配下になる。
- provider の起動引数の末尾に次を足す。本文は引数に載せない。

  ```text
  -- "次のファイルを読み、その依頼に従ってください: <セッションディレクトリ>/initial-prompt.md"
  ```

- 引数で渡せる provider は `ProviderConfig.initialPromptArgs` で宣言する。現在は claude だけ。
- 元ファイルは Lictor が消さない。後始末は呼び出し元が持つ。

### 二重投入しない

- 引数で渡せた起動では、本文 (正規化後) が一致する最初の inject を打鍵せず捨てる。
  2 件目以降は意図した再送として通す。
- 本文が一致する委託 prompt (`CONCORDIA_DELEGATION_PROMPT_FILE`) は打鍵しない。
- 呼び出し元は引数で渡せたかを知らなくても、従来どおり同じ本文を inject してよい。
  前置きなどを足すと別の本文になり打鍵されるため、ファイルには inject する文字列と同じものを書く。

### 渡せないとき

引数を足さず従来どおり起動し、stderr に理由コードを出し、Concordia の session event
`lictor.initial_prompt.fallback` (`reason`, `provider`) を best-effort で記録する。本文と
path は載せない。依頼文は呼び出し元の inject (打鍵経路) で届く。

| reason | 条件 |
|---|---|
| `provider-unsupported` | provider が引数の形を宣言していない |
| `session-dir-missing` | セッションディレクトリを持たない起動 |
| `args-already-end-options` | 指定済みの provider 引数に `--` がある |
| `path-not-absolute` / `file-not-found` / `not-a-file` / `file-unreadable` | path の検査 |
| `file-too-large` / `invalid-utf8` / `empty` | 内容の検査 |
| `unsafe-session-path` | セッションディレクトリの path に `"`、`%`、改行がある |
| `stage-failed` | 複製の書き込みに失敗した |

## テスト

`tests/initial-prompt.test.ts`、`tests/initial-prompt-echo.test.ts`。実 claude が引数を受け取って
最初のターンを始めることは、起動して確かめる runtime check の対象。
