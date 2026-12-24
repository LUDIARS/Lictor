# C++ 版の土台 (Node.js 互換の実行環境)

**Requirement ID: `SPEC-NATIVE-RUNTIME`**

## 目的

C++ 版 (`cpp/`) の業務の処理は、 移植元の TS と 1 対 1 で読み比べられる形に保つ。 そのために、 TS が Node.js から
借りていた動作 (実行モデル、 標準 API、 文字列の扱い) を、 同じ意味の部品として 1 か所に置く。
ドメインは `native-runtime`。 **どの業務ドメインにも依存しない** (層は infrastructure)。

## 部品

OS ごとの処理は `<name>_posix.cpp` / `<name>_win.cpp` に分け、 間の約束は `<name>_detail.hpp` に置く。

| 部品 | Node のもの | 守ること |
|---|---|---|
| `rt.cpp` / `rt.hpp` | イベントループ、 `await`、 タイマー | 業務のコードは js lock を持って動き、 待つ間だけ外す |
| `jsutil.cpp` / `jsutil_posix.cpp` / `jsutil_win.cpp` (`fsx::` / `str::` / `js::`) | `node:fs`、 文字列、 JSON の読み取り | パスは UTF-8 で受け渡す。 残すファイルは `fsx::write_atomic` (一時ファイル → 同期 → rename) で書く。 長さは UTF-16 の単位で数える |
| `fs_stat_posix.cpp` / `fs_stat_win.cpp` | `lstatSync`、 `statSync`、 排他の作成 | ファイルの同一性は device・inode・作成時刻で見る |
| `platform.cpp` / `platform_posix.cpp` / `platform_win.cpp` | 環境変数、 引数、 標準入出力、 ホームの場所 | Windows では W 系の API を使い、 日本語の名前を壊さない |
| `node_path.cpp` | `node:path` | posix と win32 の両方を持ち、 `native` がこの OS の側を選ぶ |
| `numeric.hpp` | 数の変換 | 全文字を読めたときだけ成功。 狭い型へは範囲を確かめて入れる |
| `js_json.cpp` / `js_date.cpp` | `JSON.stringify`、 `Date.parse` | TS 版も書くファイルと hook の出力は 1 バイトも違えない |
| `http.cpp` | `fetch` | 待つ間は js lock を外す |
| `process.cpp` / `process_posix.cpp` / `process_win.cpp` | `node:child_process` | 呼ぶ側が求めたときだけ shell を通す |
| `pty.cpp` / `pty_posix.cpp` / `pty_win.cpp` | `node-pty`、 raw mode の端末 | Windows は ConPTY、 ほかは forkpty |
| `signals_posix.cpp` / `signals_win.cpp` | `process.on("SIGINT")` など | 登録した信号は既定の動作 (終了) に代わる |
| `terminal.cpp` | `process.stdout.write` | 書き手が複数でも、 1 回の書き込みを途中で割らない |
| `text.cpp` | `sanitizeTitle` / `sanitizeRenameArg` / `sanitizeKeySeq` / `sanitizeSlashCmd` | 端末と pty へ書く前に必ず通す (trust boundary) |
| `contract_runtime.cpp` | Augur の `contract-runtime.ts` | 契約の判定だけを記録し、 引数と結果は残さない |

## 確かめ方

`cpp/tests/test_main.cpp` が、 Node と TS から作った見本 (`node-cases.json`、 `sanitizer-cases.json`) と突き合わせる。

## 関連

- 計画: [`../plan/2026-12-13-cpp-migration.md`](../plan/2026-12-13-cpp-migration.md)
- ドメインの分け方: [`domain-taxonomy.lictor.md`](./domain-taxonomy.lictor.md)
