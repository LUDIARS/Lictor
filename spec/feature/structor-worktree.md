# Structor による worktree 操作 (`/v1/worktree`・`lictor cli wt`)

**Requirement ID: `SPEC-LI-STRUCTOR-WORKTREE`**

## 目的

Lictor に接続したセッション (wrap・Remote Control への attach) は LUDIARS の正規の経路として扱う
(2026-12-10 持ち主の判断)。 worktree の作成・片付けは個別の権限管理を設けず、 前提条件を自分で確かめる
Structor (LUDIARS/Structor) に任せる。 Lictor はその Structor を、 セッションの LLM (`lictor cli wt`) と、
sidecar に届く HTTP 要求 (Concordia などのローカルの呼び出し元) の両方から使えるようにする。

実装: [`../../src/structor/`](../../src/structor/)、 sidecar の `POST /v1/worktree`
([`../../src/sidecar.ts`](../../src/sidecar.ts))、 CLI の `wt` ([`../../src/client.ts`](../../src/client.ts))。

## 操作

| op | Structor | 用途 |
|---|---|---|
| `add` (`repo`, `path`, `branch`) | `worktree add <repo> <path> <branch>` | ローカル main を起点に task 用 worktree を作る |
| `remove` (`path`) | `worktree remove <path>` | 取り込み済みの worktree を片付ける (junction・ignored の中身も) |
| `prune` (`repo`) | `worktree prune <repo>` | 実体の無い worktree 登録を掃除する |
| `link-deps` (`worktree`) | `link-deps <worktree>` | 本体の node_modules を worktree へ共有する |
| `branch-remove` (`repo`, `branch`) | `branch remove <repo> <branch>` | 取り込み済みで作業ツリーの無いブランチを消す |

ほかの Structor の操作 (lock の削除・safe.directory・config の修復・外部コードの取り込みなど) は扱わない。

## 要求と応答

`POST /v1/worktree` body: `{ "op": "<op>", ...上の表の引数 }`。

- パスは絶対パスだけ受ける (Windows・POSIX のどちらの形でもよい)。 1024 文字まで。 先頭が `-` の値
  (Structor のフラグとして読まれる) と制御文字は断る (`invalid_<key>`)。
- `branch` は `^[A-Za-z0-9][A-Za-z0-9._/-]{0,199}$` で、 `..`・`//`・末尾の `/`・`.`・`.lock` を含まない
  (`invalid_branch`)。
- 表に無い op は `unknown_op`、 op ごとの引数以外のキーは `unexpected_field` (400)。
- Structor は shell を通さず `--json` 付きで起動する。 場所は `LICTOR_STRUCTOR_BIN` >
  `%LOCALAPPDATA%\Structor\bin\structor.exe` (Windows)。
- 応答 body: `{ op, status, exit_code, operation?, result?, error?: {code, message} }`。

| Structor | status | HTTP |
|---|---|---|
| 終了 0 | `done` | 200 |
| 終了 3 (断り。 `error.code` に理由) | `refused` | 409 |
| 終了 2 (使い方) | `usage` | 400 |
| 終了 1・読めない出力 | `error` | 502 |
| 時間切れ (180 秒) | `error` (`structor_outcome_unknown`) | 502 |
| 実行ファイルが無い・未設定 | `unavailable` | 503 |

- 断られた操作は、 理由の条件を満たしてから同じ要求を出し直す。 素の `git worktree remove`・
  `git branch -D`・`rm` などに切り替えて回避しない。
- 時間切れは Structor が途中まで進めた可能性がある。 同じ操作を再送せず、 worktree / ブランチの状態を
  読んで確かめる。
- Concordia を介さないので、 Concordia が無い (`LICTOR_DISABLE_CONCORDIA=1` など) ときも使える。
- sidecar の 127.0.0.1 限定はほかの endpoint と同じ。

## CLI

```sh
lictor cli wt add <repo> <path> <branch>
lictor cli wt remove <path>
lictor cli wt prune <repo>
lictor cli wt link-deps <worktree>
lictor cli wt branch-remove <repo> <branch>
```

- 相対パスはコマンドを打った場所 (cwd) から絶対パスにして sidecar へ渡す。
- 応答 body をそのまま表示する。 終了コードは断り 3・使い方 2・それ以外の失敗 1 (Structor と同じ)。
- 片付けるセッション自身の shell が対象の worktree の中にいると Structor は `worktree_in_use` で断る。
  対象の外 (本体の checkout など) から実行する。

## 扱わないもの (この版)

- Concordia から片付けを指示する経路 (マージ後の自動片付けなど)。 Concordia は session の
  `metadata.lictor_port` で sidecar を引き、 `POST /v1/worktree` を呼べる。 どの通知で何を片付けるかは
  Concordia 側で決める。

## テスト

`tests/structor-worktree.test.ts`: 要求の検証 (絶対パス・フラグ・制御文字・ブランチ名・余計なキー)、
引数の組み立て、 終了コードと JSON の分類、 実行ファイルの解決、 CLI の相対パスの解決。 Structor 自体は起動しない。
